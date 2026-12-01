"""Discover and install every packaged translation using the firmware's parsers."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

root, checker, installer = sys.argv[1:]
sys.path.insert(0, str(Path(root) / "scripts"))
from package_language_catalog import package, sha256, write_artifacts


with tempfile.TemporaryDirectory() as tmp:
    output = Path(tmp)
    for channel in ("stable", "rc"):
        files = package("round-trip", channel, "1" * 40)
        write_artifacts(output, files)
        path, = output.glob(f"catalogs/{channel}/translation/*/*.json")
        source, keyset = path.parent.name, path.stem
        args = [checker, output, channel, source, keyset]
        result = subprocess.check_output(args, text=True).splitlines()
        rows, references = {}, {}
        for line in result:
            kind, *fields = line.split("\t")
            if kind == "pack":
                code, *details = fields
                assert code not in rows
                rows[code] = details
                references[code] = []
            else:
                assert kind == "ref"
                references[code].append(fields)
        meta = json.loads(path.read_bytes())
        snapshot = output / "snapshots" / meta["revision"]
        notices, sources = [json.loads((snapshot / meta[key]).read_bytes())["translation"]
                            for key in ("notices", "sources")]
        template = json.loads((snapshot / "editor/language-template.json").read_bytes())
        expected = {lang["code"]: lang for lang in template["languages"] if "translation" in lang}
        assert set(rows) == set(expected)
        for code, (name, size, digest, asset) in rows.items():
            payload = (output / asset).read_bytes()
            assert expected[code]["name"] == name and expected[code]["translation"]["sha256"] == digest
            assert sha256(payload) == digest and len(payload) == int(size)
            subprocess.run([installer, output / asset, code, source, keyset], stdout=subprocess.DEVNULL, check=True)
            expected_refs = notices[code]["files"] + sources[code]["files"]
            assert references[code] == [[str(ref["bytes"]), ref["sha256"], ref["path"]] for ref in expected_refs]
            for index in (notices, sources):
                refs = index[code]["files"]
                assert 0 < len(refs) <= 16
                for ref in refs:
                    file = output / ref["path"]
                    assert (snapshot / "source") in file.parents
                    body = file.read_bytes()
                    assert 0 < len(body) == ref["bytes"] <= 2097152 and sha256(body) == ref["sha256"]
        for field, invalid in (("source", "0" * 64), ("keyset", "0" * 64),
                               ("channel", "stable" if channel == "rc" else "rc")):
            path.write_text(json.dumps({**meta, field: invalid}, ensure_ascii=False), encoding="utf-8")
            assert subprocess.run(args).returncode != 0
        path.write_bytes(files[str(path.relative_to(output))])
        print(f"{channel}: {len(rows)} catalog entries and companion sets verified")
