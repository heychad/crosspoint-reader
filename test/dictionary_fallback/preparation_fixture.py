"""Exercise the Mac preparation command and hand its result to the native reader."""
import gzip
import struct
import subprocess
import sys
from pathlib import Path


def check_preparation(work, executable, tool):
    folder = work / "dictionaries/Prepared"
    folder.mkdir(parents=True)
    stem = "english.words"
    data, idx, syn = bytearray(), bytearray(), bytearray()
    for ordinal in range(513):
        definition = f"Definition {ordinal}".encode()
        idx.extend(f"entry{ordinal:04d}\0".encode() + struct.pack(">II", len(data), len(definition)))
        data.extend(definition)
        syn.extend(f"alias{ordinal:04d}\0".encode() + struct.pack(">I", ordinal))

    for ext, contents in [(".dict.dz", data), (".idx.gz", idx), (".syn.dz", syn)]:
        (folder / (stem + ext)).write_bytes(gzip.compress(contents))
    (folder / "._junk.idx").touch()
    command = [sys.executable, tool, "prep", folder]
    subprocess.run(command, check=True)
    subprocess.run(command, check=True)
    subprocess.run([executable, "--check-prepared"], cwd=work, check=True)
    assert (folder / (stem + ".dict")).read_bytes() == data

    check_merge(work, executable, tool, folder)

    def reject():
        before = {p.name: p.read_bytes() for p in folder.iterdir()}
        assert subprocess.run(command, capture_output=True).returncode == 1
        assert before == {p.name: p.read_bytes() for p in folder.iterdir()}

    syn_path = folder / (stem + ".syn")
    for invalid in [syn[:-1], b"bad\0" + struct.pack(">I", 513)]:
        syn_path.write_bytes(invalid)
        reject()
    syn_path.write_bytes(b"")
    subprocess.run(command, check=True)
    (folder / (stem + ".ifo")).write_text("idxoffsetbits=64\n")
    reject()
    (folder / (stem + ".ifo")).unlink()
    (folder / (stem + ".dict")).unlink()
    (folder / (stem + ".dict.dz")).write_bytes(gzip.compress(data)[:-4])
    reject()


def check_merge(work, executable, tool, first):
    second = work / "other"
    second.mkdir()
    # A fixed HTML entry followed by binary media, sharing a headword
    # with the first dictionary. The synonym must keep its source ordinal.
    payloads = [b"<b>Early entry</b>\0\x00\x01", b"<b>Second definition</b>\0\xff\x00"]
    offset = 0
    with (second / "two.idx").open("wb") as idx:
        for word, data in zip([b"aardvark", b"entry0512"], payloads):
            idx.write(word + b"\0" + struct.pack(">II", offset, len(data)))
            offset += len(data)
    (second / "two.dict").write_bytes(b"".join(payloads))
    (second / "two.syn").write_bytes(b"other\0" + struct.pack(">I", 1))
    (second / "two.ifo").write_text("sametypesequence=hW\n")
    output = work / "dictionaries/Merged"
    cli = [sys.executable, tool]
    subprocess.run(cli + ["prep", second], check=True)
    command = cli + ["merge", "--source", first, "--source", second, "--output", output]
    inputs = {p: p.read_bytes() for folder in (first, second) for p in folder.iterdir()}
    subprocess.run(command, check=True)
    assert all(p.read_bytes() == data for p, data in inputs.items())
    assert (output / "merged.dict").read_bytes().endswith(b"W\x00\x00\x00\x02\xff\x00")
    for word, expected in [
        ("entry0512", ["Definition 512", "<b>Second definition</b>"]),
        ("alias0512", ["Definition 512"]),
        ("other", ["<b>Second definition</b>"]),
    ]:
        result = subprocess.run(cli + ["lookup", output, word], capture_output=True, text=True, check=True)
        assert result.stdout.splitlines() == expected
    assert subprocess.run(cli + ["lookup", output, "missing"], capture_output=True).returncode == 1
    subprocess.run([executable, "--check-merged"], cwd=work, check=True)

    # Re-merging an inline dictionary must preserve its typed fields.
    again = work / "Again"
    subprocess.run(cli + ["merge", "--source", output, "--source", second, "--output", again], check=True)
    result = subprocess.run(cli + ["lookup", again, "other"], capture_output=True, text=True, check=True)
    assert result.stdout.splitlines() == ["<b>Second definition</b>"] * 2
    # Fixed text dictionaries can keep their original compact field encoding.
    plain = work / "Plain"
    plain.mkdir()
    (plain / "one.idx").write_bytes(b"apple\0" + struct.pack(">II", 0, 5))
    (plain / "one.dict").write_bytes(b"fruit")
    fixed = work / "Fixed"
    subprocess.run(cli + ["merge", "--source", plain, "--source", first, "--output", fixed], check=True)
    assert "sametypesequence=m" in (fixed / "merged.ifo").read_text()
    assert subprocess.check_output(cli + ["lookup", fixed, "apple"], text=True) == "fruit\n"
    assert subprocess.run(cli + ["lookup", fixed, "Apple"], capture_output=True).returncode == 1

    snapshot = {p: p.read_bytes() for p in output.iterdir()}
    assert subprocess.run(command, capture_output=True).returncode == 1
    assert all(p.read_bytes() == value for p, value in snapshot.items())
    (second / "two.syn").write_bytes(b"bad\0" + struct.pack(">I", 99))
    failed_output = work / "dictionaries/Failed"
    assert subprocess.run(command[:-1] + [failed_output], capture_output=True).returncode == 1
    assert not failed_output.exists() and not list(failed_output.parent.glob(".merge-*"))
