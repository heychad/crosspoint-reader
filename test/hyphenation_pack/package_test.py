#!/usr/bin/env python3
"""Verify distributable packs and run them through the actual flash store."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib
import zipfile

root = Path(sys.argv[1])
spec = importlib.util.spec_from_file_location("packs", root / "scripts/package_hyphenation.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
entries = module.artifacts(root)
assert not any(name.startswith(".crosspoint/") for name in entries)
assert entries == module.artifacts(root)
manifest = json.loads(entries["hyphenation-manifest.json"])
for name, digest in manifest["sha256"].items():
    assert hashlib.sha256(entries[name]).hexdigest() == digest
with tempfile.TemporaryDirectory() as temp:
    paths = []
    for code in module.CODES:
        name = f".crossink/hyphenation/hyph-{code}.cphyph"
        data = entries[name]
        magic, version, identity, left, right, flags, reserved, root_offset, size, crc = struct.unpack("<4sB2sBBBHIII", data[:24])
        assert (magic, version, identity, left, right, flags, reserved) == (b"CPHY", 1, code.encode(), 2, 2, 0, 0)
        assert size == len(data) - 24 and root_offset < size
        assert crc == zlib.crc32(data[24:])
        path = Path(temp) / f"hyph-{code}.cphyph"
        path.write_bytes(data)
        paths.append(str(path))
    subprocess.run([sys.argv[2], *paths], check=True)
assert ".crossink/hyphenation/hyph-en.cphyph" not in entries
assert len([name for name in entries if name.endswith(".tex")]) == 9
sys.path.insert(0, str(root / "scripts"))
import package_hyphenation_sd as sd

extra = "bg ca cs da fi gl hr is ku la lt nl no sl sq".split()
expanded = sd.release_artifacts(root)
assert expanded == sd.release_artifacts(root)
assert all(expanded[name] == data for name, data in entries.items() if name != "hyphenation-manifest.json")
manifest = json.loads(expanded["hyphenation-manifest.json"])
assert set(manifest["languages"]) == set(module.CODES).union(extra)
for name, digest in manifest["sha256"].items():
    assert hashlib.sha256(expanded[name]).hexdigest() == digest

with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    archive = temp / "rc.zip"
    subprocess.run([sys.executable, root / "scripts/package_hyphenation.py", "--include-sd",
                    "--output", archive], check=True)
    with zipfile.ZipFile(archive) as bundle:
        for name, data in expanded.items():
            assert bundle.read(name) == data
    paths = []
    for code in extra:
        filename = f"hyph-{code}.cphyph"
        path = temp / filename
        path.write_bytes(expanded[f".crossink/hyphenation/{filename}"])
        paths.append(path)
    subprocess.run([sys.argv[2], "--sd-packs", *paths], check=True)
    absent = temp / "absent.bin"
    subprocess.run([sys.argv[2], "--fallback", absent], check=True)
    assert not absent.exists()
    foreign = temp / "foreign.bin"
    contents = b"foreign layout" * 1000
    foreign.write_bytes(contents)
    subprocess.run([sys.argv[2], "--fallback", foreign], check=True)
    assert foreign.read_bytes() == contents
    german = temp / "hyph-de.cphyph"
    german.write_bytes(expanded[".crossink/hyphenation/hyph-de.cphyph"])
    danish = temp / "hyph-da.cphyph"
    subprocess.run([sys.argv[2], "--reader", temp / "flash.bin", german, danish], check=True)

    # Every process starts cold, as the X4 Pro does when the user restarts.
    image = temp / "settings-flash.bin"
    ui_slots = b"U" * (2 * 65536)
    erased = b"\xff" * (0x360000 - len(ui_slots)) + ui_slots
    def edit(*args):
        subprocess.run([sys.argv[2], "--edit", image, *args], check=True)
    image.write_bytes(b"unknown filesystem" + erased[len(b"unknown filesystem"):])
    foreign_bytes = image.read_bytes()
    edit("install", "de", german, "hyphenation storage unavailable")
    assert image.read_bytes() == foreign_bytes
    image.write_bytes(erased)
    edit("install", "de", german, "installed; restart required")
    edit("present", "de")
    original = image.read_bytes()
    edit("install", "de", german, "unchanged")
    broken = temp / "invalid"
    broken.mkdir()
    mismatched = broken / danish.name
    mismatched.write_bytes(german.read_bytes())
    edit("install", "da", mismatched, "invalid pack or checksum")
    mismatched.write_bytes(danish.read_bytes()[:-1])
    edit("install", "da", mismatched, "invalid pack or checksum")
    assert image.read_bytes() == original
    edit("present", "de")
    edit("install", "da", danish, "installed; restart required")
    edit("present", "da")
    edit("present", "de")
    edit("remove", "de", "-", "installed; restart required")
    edit("absent", "de")
    edit("present", "da")
    assert image.read_bytes()[-len(ui_slots):] == ui_slots
    # CrossInk's compact flash and SD image use bank-relative offsets. Build
    # both layouts from the same real, installed dictionaries and UI slots.
    native = image.read_bytes()
    native_bank = (len(native) - len(ui_slots)) // 2
    compact_bank = 512 * 1024
    compact_bytes = native[:compact_bank] + native[native_bank:native_bank + compact_bank] + ui_slots
    flash = temp / "compact.bin"
    flash.write_bytes(compact_bytes)
    card = temp / "card"
    card.mkdir()
    cache = card / ".crosspoint" / "asset-cache.bin"
    def compact(*args, **env):
        subprocess.run([sys.argv[2], "--edit", flash, *args], check=True,
                       env={**os.environ, "CROSSINK_TEST_SD": str(card), **env})
    compact("present", "da")
    compact("absent", "de")
    compact("absent", "da", CROSSINK_TEST_NO_PSRAM="1")
    compact("absent", "da", CROSSINK_TEST_ALLOC_FAIL="1")
    assert not cache.exists()
    unavailable = "hyphenation storage unavailable"
    for action in ("lookup-fail", "sync-fail", "verify-fail", "close-fail", "rename-fail"):
        compact(action, "de", german, unavailable)
        assert not cache.exists() and not cache.with_suffix(".bin.tmp").exists()
        assert flash.read_bytes() == compact_bytes
    compact("install", "de", german, "installed; restart required")
    assert cache.stat().st_size == len(native) and cache.read_bytes()[-len(ui_slots):] == ui_slots
    compact("present", "da")
    compact("present", "de")
    saved = cache.with_suffix(".saved")
    for action in ("detach", "swap"):
        compact(action, "da", cache, saved)
        if action == "detach":
            assert not cache.exists()
        else:
            assert cache.read_bytes() == b"\xff" * len(native)
        saved.replace(cache)
    compact("remove", "de", "-", "installed; restart required")
    compact("absent", "de")
    compact("present", "da")
    assert cache.read_bytes()[-len(ui_slots):] == ui_slots
    cache.write_bytes(b"truncated")
    compact("absent", "da")
    compact("install", "de", german, unavailable)
    assert cache.read_bytes() == b"truncated" and flash.read_bytes() == compact_bytes


# These pinned official CrossPoint assets were also exercised in eInk-QEMU.
for code, expected in {
    "da": "8341dacb3bdd700f711da687a5cee9d190f893e393ca89b1d0b671cd5411b57d",
    "fi": "6795e11871bdce7ae46333bbcdb9fd73d2a2eaa9752301f9aa02f5edcb8e9246",
}.items():
    assert manifest["sha256"][f".crossink/hyphenation/hyph-{code}.cphyph"] == expected

for code, raw in (("en", b"12345"), ("da", b"1234"), ("da", b"\0\0\0\4" + b"x" * sd.MAX_SOURCE_SIZE)):
    try:
        sd.wrap_trie(code, raw)
    except ValueError:
        pass
    else:
        raise AssertionError("An invalid SD trie was packaged")
print("Nine legacy and fifteen SD packs, release ZIP, checksums, notices and flash installation passed")
