#!/usr/bin/env python3
"""Build a local CrossInk v1 download catalog from this fork's menu translations."""
import argparse
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from gen_i18n import parse_yaml_file
from generate_language_template import ROOT, generate, sha256, write_artifacts


def encode(value):
    return (json.dumps(value, ensure_ascii=False, separators=(",", ":"), sort_keys=True) + "\n").encode()


def package(version, channel, commit=None):
    if channel not in ("stable", "rc"):
        raise ValueError("expected stable or rc channel")
    editor = generate(version, commit)
    template = json.loads(editor["language-template.json"])
    translations = sorted((ROOT / "lib/I18n/translations").glob("*.yaml"))
    originals = {parse_yaml_file(str(path))["_language_code"]: str(path.relative_to(ROOT))
                 for path in translations}
    common = ["scripts/gen_i18n.py", "scripts/generate_language_template.py", originals["EN"]]
    source_paths = {*common, *originals.values(), "LICENSE", "scripts/package_language_catalog.py",
                    "docs/downstream/CROSSINK_NOTICE.md"}
    sources = {path: (ROOT / path).read_bytes() for path in sorted(source_paths)}
    inputs = {path: sha256(data) for path, data in {**sources, **editor}.items()}
    revision = sha256(b"x4pro-menu-packs-v1\n" + encode(inputs))[:40]
    base = f"snapshots/{revision}"
    files = {f"{base}/editor/{path}": data for path, data in editor.items()}
    refs = {}
    for path, data in sources.items():
        key = f"{base}/source/firmware/{path}"
        files[key] = data
        refs[path] = {"path": key, "bytes": len(data), "sha256": sha256(data)}

    entries, notices, companions = [], {}, {}
    for item in template["languages"]:
        if "translation" not in item:
            continue
        code, ref = item["code"], item["translation"]
        data = editor[ref["filename"]]
        digest = sha256(data)
        if digest != ref["sha256"]:
            raise ValueError(f"{code}: pack checksum mismatch")
        files[f"{base}/translation/{digest}.yaml"] = data
        entries.append({"code": code, "name": item["name"], "bytes": len(data), "sha256": digest})
        notices[code] = {"license": "MIT", "files": [refs["LICENSE"], refs["docs/downstream/CROSSINK_NOTICE.md"]]}
        companions[code] = {"revision": template["sourceCommit"], "provenance": "local-working-files",
                            "files": [refs[originals[code]], *(refs[name] for name in common)]}
    files[f"{base}/notices.json"] = encode({"translation": notices})
    files[f"{base}/sources.json"] = encode({"translation": companions})
    source, keyset = template["englishSourceSha256"], template["keysetSha256"]
    catalog = encode({"schema": 1, "kind": "translation", "channel": channel, "revision": revision,
                      "format": 1, "requires": 0, "notices": "notices.json", "sources": "sources.json",
                      "source": source, "keyset": keyset, "entries": entries})
    if not 0 < len(entries) <= 48 or len(catalog) > 8192:
        raise ValueError("menu catalog exceeds reader limits")
    files[f"catalogs/{channel}/translation/{source}/{keyset}.json"] = catalog
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--channel", choices=("stable", "rc"), required=True)
    parser.add_argument("--output-dir", type=Path, required=True, help="New directory for the local package")
    args = parser.parse_args()
    output = args.output_dir
    if output.exists():
        parser.error("choose a new output directory")
    files = package(args.version, args.channel)
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as tmp:
        staging = Path(tmp) / "package"
        write_artifacts(staging, files)
        staging.rename(output)
    print(f"Packaged {next(path for path in files if path.startswith('catalogs/'))} under {output}")


if __name__ == "__main__":
    main()
