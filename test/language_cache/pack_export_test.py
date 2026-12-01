"""Round-trip the fork's community translations through CrossInk's slot format."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

root, checker = sys.argv[1:]
sys.path.insert(0, str(Path(root) / "scripts"))
from generate_language_template import generate, write_artifacts
from gen_i18n import parse_yaml_file

with tempfile.TemporaryDirectory() as tmp:
    output = Path(tmp)
    artifacts = generate("test", "1" * 40)
    write_artifacts(output, artifacts)
    catalog = json.loads(artifacts["language-template.json"])
    packs = [item for item in catalog["languages"] if "translation" in item]
    source_dir = Path(root) / "lib/I18n/translations"
    sources = {}
    for path in source_dir.glob("*.yaml"):
        values = parse_yaml_file(str(path))
        sources[values["_language_code"]] = values
    assert {item["code"] for item in packs} == set(sources) - {"EN"}
    by_key = {entry["key"]: entry for entry in catalog["entries"]}
    assert by_key["STR_STATS_RESTORE_SUMMARY"]["formatted"]
    assert not by_key["STR_GO_TO_PERCENT"]["formatted"]
    for item in packs:
        ref = item["translation"]
        path = output / ref["filename"]
        assert hashlib.sha256(path.read_bytes()).hexdigest() == ref["sha256"]
        args = [checker, path, item["code"], catalog["englishSourceSha256"], catalog["keysetSha256"]]
        fields = subprocess.check_output(args).decode("utf-8").split("\0")
        assert fields.pop() == "" and len(fields) % 2 == 0
        decoded = dict(zip(fields[::2], fields[1::2]))
        values = dict((key, json.loads(value)) for key, value in
                      (line.split(": ", 1) for line in path.read_text(encoding="utf-8").splitlines()))
        translated = {key: value for key, value in sources[item["code"]].items() if key in by_key and value}
        assert {key: value for key, value in values.items() if key in by_key} == translated, item["code"]
        expected = {key: value for key, value in translated.items() if key in by_key and
                    by_key[key]["active"] and value != by_key[key]["english"]}
        assert decoded == expected, item["code"]
    assert subprocess.run([*args[:-1], "0" * 64]).returncode == 1
    print(f"{len(packs)} translations validated, installed, and reopened")
