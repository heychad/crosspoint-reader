"""Exercise the device's fixed GitHub destinations with simulated HTTPS responses."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

root, checker = sys.argv[1:]
sys.path.insert(0, str(Path(root) / "scripts"))
from package_language_catalog import package

with tempfile.TemporaryDirectory() as directory:
    catalog, payload = (Path(directory) / name for name in ("catalog", "payload"))
    for channel in ("stable", "rc"):
        files = package("transport-test", channel, "1" * 40)
        doc, = (data for path, data in files.items() if path.startswith("catalogs/"))
        catalog.write_bytes(doc)
        meta = json.loads(doc)
        pack = next(row for row in meta["entries"] if row["code"] == "FR")
        payload.write_bytes(files[f"snapshots/{meta['revision']}/translation/{pack['sha256']}.yaml"])
        subprocess.run([checker, "translation", channel, "standard", catalog, payload, "FR"], check=True)
        for code, group in (("fr", "standard"), ("fi", "supplement")):
            body = b"dictionary transfer" * 90
            payload.write_bytes(body)
            doc = {k: v for k, v in meta.items() if k not in ("source", "keyset")}
            doc.update(kind="hyphenation", entries=[dict(code=code, bytes=len(body), sha256=hashlib.sha256(body).hexdigest())])
            catalog.write_text(json.dumps(doc))
            subprocess.run([checker, "hyphenation", channel, group, catalog, payload, code], check=True)
