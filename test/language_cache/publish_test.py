"""Exercise the publisher with real commits and a disposable local Git remote."""
from functools import cache
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from publish_x4pro_menu_packs import REF, build_tree, git, publish

revision = git(ROOT, "rev-parse", "HEAD").decode().strip()
with TemporaryDirectory() as workspace, patch.dict(os.environ, {
    "GIT_AUTHOR_NAME": "Pack test", "GIT_AUTHOR_EMAIL": "test@example.invalid",
    "GIT_COMMITTER_NAME": "Pack test", "GIT_COMMITTER_EMAIL": "test@example.invalid",
}):
    root = Path(workspace)
    remote = root / "remote.git"
    subprocess.run(["git", "init", "--quiet", "--bare", str(remote)], check=True)
    git(remote, "config", "uploadpack.allowFilter", "true")
    url = remote.as_uri()
    def run(channel, apply):
        with TemporaryDirectory(dir=root) as temp:
            return publish(ROOT, revision, channel, Path(temp), url, apply)

    assert run("stable", False) is None
    assert git(remote, "for-each-ref") == b""
    first = run("stable", True)
    listing = git(remote, "ls-tree", "--name-only", "-r", first).decode().splitlines()
    assert all(path.startswith("assets/") for path in listing)
    catalog_path, = (path for path in listing if path.startswith("assets/catalogs/"))
    catalog = json.loads(git(remote, "show", first + ":" + catalog_path))
    source_paths = git(ROOT, "ls-tree", "--name-only", "-r", revision, "--", "lib/I18n/translations")
    languages = sum(path.endswith(b".yaml") for path in source_paths.splitlines()) - 1  # English is built in.
    assert catalog["channel"] == "stable" and len(catalog["entries"]) == languages
    @cache
    def contents(path):
        return git(remote, "show", first + ":" + path)
    snapshot = "assets/snapshots/" + catalog["revision"] + "/"
    indexes = [json.loads(contents(snapshot + name))["translation"]
               for name in ("sources.json", "notices.json")]
    for entry in catalog["entries"]:
        data = contents(snapshot + "translation/" + entry["sha256"] + ".yaml")
        assert len(data) == entry["bytes"] and hashlib.sha256(data).hexdigest() == entry["sha256"]
        for index in indexes:
            for ref in index[entry["code"]]["files"]:
                data = contents("assets/" + ref["path"])
                assert len(data) == ref["bytes"] and hashlib.sha256(data).hexdigest() == ref["sha256"]
    assert run("stable", True) == first
    second = run("rc", True)
    assert git(remote, "rev-parse", second + "^").decode().strip() == first
    changed, = git(remote, "diff", "--name-only", first, second).decode().splitlines()
    assert changed == catalog_path.replace("/stable/", "/rc/")

    # Replacing the catalog may never alter an already published snapshot.
    fake = root / "package"
    damaged = fake / snapshot.removeprefix("assets/") / "sources.json"
    damaged.parent.mkdir(parents=True)
    damaged.write_bytes(b"changed existing snapshot")
    try:
        build_tree(remote, second, fake)
    except ValueError as exc:
        assert "existing asset conflicts" in str(exc)
    else:
        raise AssertionError("immutable snapshot replacement was accepted")

    # A different publisher wins the race while this one is preparing the first channel.
    git(remote, "update-ref", "-d", REF, second)
    def competing_push(repo, *args, data=None):
        if args[0] == "push":
            git(remote, "update-ref", REF, second)
        return git(repo, *args, data=data)
    with patch("publish_x4pro_menu_packs.git", competing_push):
        try:
            run("stable", True)
        except subprocess.CalledProcessError as exc:
            assert exc.cmd[3] == "push"
        else:
            raise AssertionError("a concurrent publication was overwritten")
    assert git(remote, "rev-parse", REF).decode().strip() == second
