"""Run resumable SD downloads against a complete pack produced by the catalog publisher."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

root, checker = sys.argv[1:]
sys.path.insert(0, str(Path(root) / "scripts"))
from package_language_catalog import package
from package_hyphenation import pack_bytes

files = package("store-test", "stable", "1" * 40)
catalog = json.loads(next(data for path, data in files.items() if path.startswith("catalogs/")))
revision = catalog["revision"]
prefix = f"snapshots/{revision}/"
entry = next(row for row in catalog["entries"] if row["code"] == "FR")
translation = files[f"{prefix}translation/{entry['sha256']}.yaml"]

for kind, code in (("translation", "FR"), ("hyphenation", "fr")):
    with tempfile.TemporaryDirectory() as directory:
        fixture, sd = (Path(directory) / name for name in ("input", "sd"))
        fixture.mkdir()
        sd.mkdir()
        doc = dict(catalog)
        body = translation
        filename = code + ".yaml"
        if kind == "hyphenation":
            filename = f"hyph-{code}.cphyph"
            body = pack_bytes(code)
            doc = {key: value for key, value in doc.items() if key not in ("keyset", "source")}
            doc.update(kind=kind, entries=[dict(code=code, bytes=len(body), sha256=hashlib.sha256(body).hexdigest())])
        (fixture / filename).write_bytes(body)
        (fixture / "catalog.json").write_text(json.dumps(doc))
        references = {}
        for name in ("notices.json", "sources.json"):
            index = json.loads(files[prefix + name])
            row = index["translation"]["FR"]
            (fixture / name).write_text(json.dumps({kind: {code: row}}))
            for ref in row["files"]:
                local = ref["path"].removeprefix(prefix)
                references[local] = files[ref["path"]]
        for local, data in references.items():
            path = fixture / local
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        (fixture / "references.txt").write_text("\n".join(references))
        subprocess.run([checker, "store", fixture, kind, code], check=True,
                       env={**os.environ, "CROSSINK_TEST_SD": str(sd)})
