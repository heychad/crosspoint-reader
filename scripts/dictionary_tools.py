#!/usr/bin/env python3
"""Prepare a local StarDict folder for Chad's X4 Pro."""

import argparse
import gzip
import mmap
import os
import shutil
import struct
import tempfile
import zlib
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
        pos = count = samples = 0
        previous = b""
        while pos < size:
            end = data.find(b"\0", pos)
            if end <= pos or end + 1 + suffix.size > size:
                raise ValueError(f"{source.name} has an incomplete entry at byte {pos}")
            word = data[pos:end]
            word.decode("utf-8")
            folded = word.lower()  # The firmware compares ASCII case, then raw bytes.
            if folded < previous:
                raise ValueError(f"{source.name} is out of lookup order at byte {pos}")
            previous = folded
            fields = suffix.unpack_from(data, end + 1)
            if suffix is WORD_LOCATION:
                offset, length = fields
                if offset + length > limit:
                    raise ValueError(f"{source.name} entry {count} points past the definitions")
            elif fields[0] >= limit:
                raise ValueError(f"{source.name} entry {count} points past the headwords")
            if count % SAMPLE_INTERVAL == 0:
                out.write(struct.pack("<I", pos))
                samples += 1
            count += 1
            pos = end + 1 + suffix.size
        out.seek(0)
        out.write(HEADER.pack(magic, 2, SAMPLE_INTERVAL, samples, size, count))
    return count


def prepare(folder):
    stem = dictionary_stem(folder)
    ifo = folder / (stem + ".ifo")
    if ifo.is_file():
        fields = dict(line.split("=", 1) for line in ifo.read_text(encoding="utf-8-sig").splitlines()
                      if "=" in line)
        if fields.get("idxoffsetbits", "32").strip() != "32":
            raise ValueError("the reader requires 32-bit StarDict offsets")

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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    prep = sub.add_parser("prep", help="expand compressed files and build reader indexes")
    prep.add_argument("folder", type=Path, help="local folder containing one dictionary")
    args = parser.parse_args()
    try:
        words, aliases = prepare(args.folder)
    except (OSError, EOFError, ValueError, zlib.error) as error:
        parser.exit(1, f"Could not prepare dictionary: {error}\n")
    print(f"Prepared {words:,} entries and {aliases:,} synonyms in {args.folder}")


if __name__ == "__main__":
    main()
