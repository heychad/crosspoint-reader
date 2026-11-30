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
