#!/usr/bin/env python3
"""Prepare, search, and merge local StarDict dictionaries for the X4 Pro."""

import argparse
import gzip
import heapq
import mmap
import os
import shutil
import struct
import tempfile
import zlib
from array import array
from contextlib import ExitStack
from pathlib import Path

# Dictionary::buildSidecar writes these six little-endian fields and one
# byte offset for every 256 source records.
HEADER = struct.Struct("<4s5I")
SAMPLE_INTERVAL = 256
WORD_LOCATION = struct.Struct(">II")
SYNONYM_TARGET = struct.Struct(">I")


def dictionary_stem(folder):
    stems = {p.name[:-len(ext)] for ext in (".idx", ".idx.gz")
             for p in folder.glob("*" + ext)
             if p.is_file() and not p.name.startswith("._")}
    if len(stems) != 1 or "" in stems:
        raise ValueError(f"{folder} must contain one StarDict index (.idx or .idx.gz)")
    return stems.pop()


def materialize(folder, stage, name, compressed_suffixes, required=True):
    plain = folder / name
    if plain.is_file():
        return plain
    for suffix in compressed_suffixes:
        compressed = folder / (name + suffix)
        if compressed.is_file():
            destination = stage / name
            with gzip.open(compressed, "rb") as source, destination.open("xb") as out:
                shutil.copyfileobj(source, out, 256 * 1024)
            return destination
    if required:
        raise ValueError(f"missing {name} or its compressed file")
    return None


def records(data, suffix, limit, name, pos=0):
    count = 0
    previous = b""
    while pos < len(data):
        end = data.find(b"\0", pos)
        if end <= pos or end + 1 + suffix.size > len(data):
            raise ValueError(f"{name} has an incomplete entry at byte {pos}")
        word = data[pos:end]
        word.decode("utf-8")
        folded = word.lower()  # The firmware compares ASCII case, then raw bytes.
        if folded < previous:
            raise ValueError(f"{name} is out of lookup order at byte {pos}")
        previous = folded
        fields = suffix.unpack_from(data, end + 1)
        if suffix is WORD_LOCATION:
            offset, length = fields
            if offset + length > limit:
                raise ValueError(f"{name} entry {count} points past the definitions")
        elif fields[0] >= limit:
            raise ValueError(f"{name} entry {count} points past the headwords")
        yield pos, word, fields
        count += 1
        pos = end + 1 + suffix.size


def write_index(source, output, magic, suffix, limit):
    size = source.stat().st_size
    if size == 0 and suffix is SYNONYM_TARGET:
        output.write_bytes(HEADER.pack(magic, 2, SAMPLE_INTERVAL, 1, 0, 0) + bytes(4))
        return 0
    if size == 0 or size > 0xffffffff:
        raise ValueError(f"{source.name} is empty or exceeds the 32-bit file limit")
    with source.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data, \
            output.open("xb") as out:
        out.write(bytes(HEADER.size))
        count = samples = 0
        for pos, word, fields in records(data, suffix, limit, source.name):
            if count % SAMPLE_INTERVAL == 0:
                out.write(struct.pack("<I", pos))
                samples += 1
            count += 1
        out.seek(0)
        out.write(HEADER.pack(magic, 2, SAMPLE_INTERVAL, samples, size, count))
    return count


def type_sequence(folder, stem):
    ifo = folder / (stem + ".ifo")
    if not ifo.is_file() or not ifo.stat().st_size:
        return b"m"  # The fork treats a missing or empty .ifo as plain text.
    fields = dict(line.split("=", 1) for line in ifo.read_text(encoding="utf-8-sig").splitlines()
                  if "=" in line)
    if fields.get("idxoffsetbits", "32").strip() != "32":
        raise ValueError("the reader requires 32-bit StarDict offsets")
    sequence = fields.get("sametypesequence", "").encode("ascii")
    if sequence and not sequence.isalpha():
        raise ValueError(f"{ifo.name} has invalid StarDict field types")
    return sequence


def prepare(folder):
    stem = dictionary_stem(folder)
    type_sequence(folder, stem)
    with tempfile.TemporaryDirectory(prefix=".prepare-", dir=folder) as tmp:
        stage = Path(tmp)
        index = materialize(folder, stage, stem + ".idx", [".gz"])
        definitions = materialize(folder, stage, stem + ".dict", [".dz"])
        synonyms = materialize(folder, stage, stem + ".syn", [".dz", ".gz"], required=False)
        qidx = stage / (stem + ".qidx")
        headwords = write_index(index, qidx, b"QIDX", WORD_LOCATION, definitions.stat().st_size)
        caches = [qidx]
        aliases = 0
        if synonyms:
            sidx = stage / (stem + ".sidx")
            aliases = write_index(synonyms, sidx, b"SIDX", SYNONYM_TARGET, headwords)
            caches.append(sidx)

        # Publish only complete files. Never overwrite a source added during
        # preparation. A retry can reuse any complete extracts already installed.
        for path in (definitions, index, synonyms):
            if path and path.parent == stage:
                os.link(path, folder / path.name)
        for cache in caches:
            cache.replace(folder / cache.name)
    return headwords, aliases


def definition_fields(payload, sequence):
    """Read fixed or inline StarDict fields, including length-prefixed binary data."""
    pos = number = 0
    while pos < len(payload) or number < len(sequence):
        if sequence:
            kind = sequence[number:number + 1]
        else:
            kind = payload[pos:pos + 1]
            pos += 1
        if not kind.isalpha():
            raise ValueError("invalid StarDict field type")
        last_fixed = bool(sequence) and number == len(sequence) - 1
        if last_fixed:
            end = len(payload)
        elif kind.islower():
            end = payload.find(b"\0", pos)
            if end < 0:
                raise ValueError("unterminated StarDict text field")
        else:
            if pos + 4 > len(payload):
                raise ValueError("incomplete binary field length")
            length, = struct.unpack_from(">I", payload, pos)
            pos += 4
            end = pos + length
            if end > len(payload):
                raise ValueError("incomplete binary field")
        yield kind, payload[pos:end]
        pos = end + int(kind.islower() and not last_fixed)
        number += 1


class PreparedDictionary:
    def __init__(self, folder, stack):
        self.stem = dictionary_stem(folder)
        self.folder = folder
        self.sequence = type_sequence(folder, self.stem)

        def mapped(ext):
            path = folder / (self.stem + ext)
            if not path.is_file():
                raise ValueError(f"missing {path.name} in {folder}; run prep first")
            stream = stack.enter_context(path.open("rb"))
            if not path.stat().st_size:
                return b""
            return stack.enter_context(mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ))

        self.data = mapped(".dict")
        self.words = mapped(".idx")
        if not self.words:
            raise ValueError(f"{self.stem}.idx is empty")
        has_syn = any((folder / (self.stem + ext)).exists() for ext in (".syn", ".syn.gz", ".syn.dz"))
        self.synonyms = mapped(".syn") if has_syn else b""

    def samples(self, synonyms=False):
        ext, magic, source = (".sidx", b"SIDX", self.synonyms) if synonyms else (".qidx", b"QIDX", self.words)
        sidecar = self.folder / (self.stem + ext)
        if sidecar.is_file():
            raw = sidecar.read_bytes()
            if len(raw) >= HEADER.size:
                tag, version, interval, samples, size, count = HEADER.unpack_from(raw)
                if ((tag, version, interval, size) == (magic, 2, SAMPLE_INTERVAL, len(source))
                        and samples == max(1, (count + interval - 1) // interval)
                        and len(raw) == HEADER.size + samples * 4):
                    offsets = [value for value, in struct.iter_unpack("<I", raw[HEADER.size:])]
                    if offsets[0] == 0 and all(a < b < size for a, b in zip(offsets, offsets[1:])):
                        return offsets, count
        raise ValueError(f"run prep to rebuild {sidecar.name}")

    def matches(self, target, synonyms, samples, limit):
        data, suffix = (self.synonyms, SYNONYM_TARGET) if synonyms else (self.words, WORD_LOCATION)
        folded = target.lower()
        lo, hi = 0, len(samples)
        while lo < hi:
            mid = (lo + hi) // 2
            start = samples[mid]
            end = data.find(b"\0", start)
            if end < start:
                raise ValueError("invalid dictionary sample offset")
            if data[start:end].lower() < folded:
                lo = mid + 1
            else:
                hi = mid
        for _, word, fields in records(data, suffix, limit, self.stem, samples[max(0, lo - 1)]):
            if word.lower() > folded:
                break
            if word == target:
                yield fields

    def definitions(self, target):
        samples, count = self.samples()
        hits = list(self.matches(target, False, samples, len(self.data)))
        if not hits and self.synonyms:
            syn_samples, _ = self.samples(synonyms=True)
            for ordinal, in self.matches(target, True, syn_samples, count):
                block, within = divmod(ordinal, SAMPLE_INTERVAL)
                entries = records(self.words, WORD_LOCATION, len(self.data), self.stem, samples[block])
                for i, (_, _, fields) in enumerate(entries):
                    if i == within:
                        hits.append(fields)
                        break
                else:
                    raise ValueError("synonym target missing from dictionary")
        for offset, size in dict.fromkeys(hits):
            yield self.data[offset:offset + size]


def lookup(folder, word):
    with ExitStack() as stack:
        source = PreparedDictionary(folder, stack)
        found = False
        for payload in source.definitions(word.encode("utf-8")):
            found = True
            for kind, value in definition_fields(payload, source.sequence):
                if kind.islower():
                    print(value.decode("utf-8"))
        if not found:
            raise ValueError(f"word not found: {word}")


def sorted_records(sources, synonyms, ordinals):
    def scan(i, source):
        if synonyms:
            entries = records(source.synonyms, SYNONYM_TARGET, len(ordinals[i]), source.stem)
        else:
            entries = records(source.words, WORD_LOCATION, len(source.data), source.stem)
        for _, word, fields in entries:
            yield word, i, fields

    streams = [scan(i, source) for i, source in enumerate(sources)]
    return heapq.merge(*streams, key=lambda row: row[0].lower())


def merge(folders, output):
    if len(folders) < 2 or len({p.resolve() for p in folders}) != len(folders):
        raise ValueError("choose at least two distinct source folders")
    if output.exists() or output.is_symlink():
        raise ValueError(f"choose a new output folder; {output} already exists")
    if any(output.resolve().is_relative_to(p.resolve()) for p in folders):
        raise ValueError("choose an output folder outside the source dictionaries")

    with tempfile.TemporaryDirectory(prefix=".merge-", dir=output.parent) as tmp, ExitStack() as stack:
        stage = Path(tmp) / "dictionary"
        stage.mkdir()
        sources = [PreparedDictionary(p, stack) for p in folders]
        ordinals = [array("I") for _ in sources]
        sequence = sources[0].sequence
        if len(sequence) != 1 or not sequence.islower() or any(s.sequence != sequence for s in sources):
            sequence = b""  # Store field types in each entry when the sources differ.
        words = aliases = 0
        with (stage / "merged.idx").open("xb") as idx, (stage / "merged.dict").open("xb") as data:
            for word, i, (offset, size) in sorted_records(sources, False, ordinals):
                source = sources[i]
                payload = source.data[offset:offset + size]
                start = data.tell()
                if sequence:
                    data.write(payload)
                else:
                    for kind, value in definition_fields(payload, source.sequence):
                        data.write(kind)
                        if kind.isupper():
                            data.write(struct.pack(">I", len(value)))
                        data.write(value)
                        if kind.islower():
                            data.write(b"\0")
                if data.tell() > 0xffffffff:
                    raise ValueError("merged definitions exceed the 32-bit file limit")
                idx.write(word + b"\0" + WORD_LOCATION.pack(start, data.tell() - start))
                ordinals[i].append(words)
                words += 1
        if any(source.synonyms for source in sources):
            with (stage / "merged.syn").open("xb") as syn:
                for word, i, (target,) in sorted_records(sources, True, ordinals):
                    syn.write(word + b"\0" + SYNONYM_TARGET.pack(ordinals[i][target]))
                    aliases += 1

        metadata = ["StarDict's dict ifo file", "version=2.4.2", "bookname=Merged dictionary",
                    f"wordcount={words}", f"idxfilesize={(stage / 'merged.idx').stat().st_size}"]
        if aliases:
            metadata.append(f"synwordcount={aliases}")
        if sequence:
            metadata.append("sametypesequence=" + sequence.decode("ascii"))
        (stage / "merged.ifo").write_text("\n".join(metadata) + "\n", encoding="utf-8")
        prepare(stage)
        # Reserve the name exclusively even when two merges finish together.
        output.mkdir()
        try:
            stage.rename(output)
        except OSError:
            output.rmdir()
            raise
    return words, aliases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    prep = sub.add_parser("prep", help="expand compressed files and build reader indexes")
    prep.add_argument("folder", type=Path, help="local folder containing one dictionary")
    search = sub.add_parser("lookup", help="print definitions for an exact headword or synonym")
    search.add_argument("folder", type=Path, help="prepared dictionary folder")
    search.add_argument("word")
    combine = sub.add_parser("merge", help="combine prepared dictionaries in a new folder")
    combine.add_argument("--source", type=Path, action="append", required=True, help="repeat for each source")
    combine.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.command == "lookup":
            lookup(args.folder, args.word)
        elif args.command == "merge":
            words, aliases = merge(args.source, args.output)
            print(f"Merged {words:,} entries and {aliases:,} synonyms into {args.output}")
        else:
            words, aliases = prepare(args.folder)
            print(f"Prepared {words:,} entries and {aliases:,} synonyms in {args.folder}")
    except (OSError, EOFError, ValueError, zlib.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
