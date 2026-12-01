"""Boot a new firmware process for each saved language selection."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

def run_case(directory, compact):
    card = directory / "sd"
    card.mkdir(parents=True)
    flash = directory / "flash"
    size = 0x80000 if compact else 0x360000
    banks = b"\x57" * (size - 131072)
    flash.write_bytes(banks + b"\xff" * 131072)
    env = {**os.environ, "CROSSINK_TEST_SD": str(card), "CROSSINK_LANGUAGE_FLASH": str(flash)}
    def boot(code, gen, path="-", *extra, **options):
        return subprocess.check_output([sys.argv[1], code, str(gen), path, *extra], text=True,
                                       env={**env, **options}).splitlines()

    image = card / ".crosspoint/asset-cache.bin" if compact else flash
    assert boot("EN", 0) == ["builtin", "Settings", "Install"]
    (card / "bad.yaml").write_text("invalid\n")
    assert "invalid language file" in boot("EN", 0, "/bad.yaml")
    if compact:
        assert not image.exists()
    template = '_language_code: "PIRATE"\n_language_name: "Pirate"\n_direction: "ltr"\n_keyboard: "EN"\nSTR_SETTINGS_TITLE: "{}"\n'
    (card / "first.yaml").write_text(template.format("First choice"))
    (card / "next.yaml").write_text(template.format("Second choice"))
    assert "invalid language file" in boot("EN", 0, "/first.yaml", PACK_EXPECTED="OTHER")
    if compact: assert not image.exists()
    assert boot("EN", 0, "/first.yaml") == ["builtin", "Settings", "Install", "ok", "1"]
    assert boot("PIRATE", 1) == ["Pirate", "First choice", "Install"]
    assert boot("PIRATE", 1, "/first.yaml")[-2:] == ["language already active", "1"]
    assert boot("PIRATE", 1, "/next.yaml") == ["Pirate","First choice","Install","ok","2"]
    assert boot("PIRATE", 1)[1] == "First choice"
    assert boot("PIRATE", 2)[1] == "Second choice"
    assert boot("PIRATE", 3)[0] == boot("OTHER", 2)[0] == "builtin"
    intact = image.read_bytes()
    assert flash.read_bytes()[:len(banks)] == banks
    if compact:
        assert boot("PIRATE", 2, "-", CROSSINK_TEST_ALLOC_FAIL="1")[0] == "builtin"
        wrong = directory / "foreign-image"
        wrong.write_bytes(b"\xff" * len(intact))
        for replacement in (str(wrong), "detach"):
            image.write_bytes(intact)
            assert boot("PIRATE", 2, "/first.yaml", replacement)[:4] == [
                "Pirate","Second choice","Install","language cache partition unavailable"]
            if replacement == str(wrong):
                assert image.read_bytes() == wrong.read_bytes()
    image.write_bytes(intact[:-131072] + b"\x00" * 131072)
    assert boot("PIRATE", 2) == ["builtin", "Settings", "Install"]

with tempfile.TemporaryDirectory() as tmp:
    for compact in (False, True):
        run_case(Path(tmp) / str(compact), compact)
print("Language install, pinned selection, restart, fallback, and card-change checks passed")
