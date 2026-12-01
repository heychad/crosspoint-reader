#!/usr/bin/env python3
"""Preview or publish menu packs from a committed X4 Pro source tree."""
import argparse
from configparser import ConfigParser
import os
from pathlib import Path
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
REMOTE = "https://github.com/heychad/crosspoint-reader.git"
REF = "refs/heads/x4pro-assets"


def git(repo, *args, data=None):
    return subprocess.check_output(["git", "-C", str(repo), *args], input=data)


def export_pack(source_repo, revision, channel, temp):
    # Read exactly the committed inputs, even when another chat is editing the checkout.
    source = temp / "source"
    source.mkdir()
    paths = ("platformio.ini", "LICENSE", "docs/downstream/CROSSINK_NOTICE.md", "src", "lib",
             "scripts/package_language_catalog.py", "scripts/generate_language_template.py", "scripts/gen_i18n.py")
    with subprocess.Popen(["git", "-C", str(source_repo), "archive", revision, "--", *paths],
                          stdout=subprocess.PIPE) as archive:
        with tarfile.open(fileobj=archive.stdout, mode="r|") as tar:
            tar.extractall(source, filter="data")
        if archive.wait():
            raise ValueError("could not export the firmware source")
    config = ConfigParser(interpolation=None, strict=False)
    config.read(source / "platformio.ini")
    version = config.get("crosspoint", "version") + "-x4pro"
    directory = temp / "package"
    subprocess.run([sys.executable, "-c",
                    "from package_language_catalog import package, write_artifacts; "
                    "from pathlib import Path; import sys; "
                    "write_artifacts(Path(sys.argv[4]), package(*sys.argv[1:4]))",
                    version, channel, revision, str(directory)], cwd=source / "scripts", check=True)
    return directory


def remote_tip(repo, remote):
    refs = git(repo, "ls-remote", "--heads", remote, REF).splitlines()
    if not refs:
        return None
    # Use the tip we actually fetched if the remote advanced after discovery.
    git(repo, "fetch", "--quiet", "--no-tags", "--depth=1", "--filter=blob:none", remote, REF)
    return git(repo, "rev-parse", "FETCH_HEAD").decode().strip()


def build_tree(repo, base, package):
    existing = {}
    if base:
        git(repo, "read-tree", base)
        for record in git(repo, "ls-tree", "-rzt", base).split(b"\0"):
            if record:
                meta, path = record.split(b"\t", 1)
                mode, _, oid = meta.split()
                existing[path] = (mode, oid)
    changes = []
    for source in sorted(package.rglob("*")):
        if not source.is_file():
            continue
        relative = source.relative_to(package)
        if relative.parts[0] not in ("catalogs", "snapshots"):
            raise ValueError(f"unexpected package path {relative}")
        path = Path("assets") / relative
        for parent in path.parents:
            entry = existing.get(os.fsencode(parent))
            if entry and entry[0] != b"040000":
                raise ValueError(f"asset directory conflicts with {parent}")
        key = os.fsencode(path)
        old = existing.get(key)
        oid = git(repo, "hash-object", "-w", "--stdin", data=source.read_bytes()).strip()
        if old == (b"100644", oid):
            continue
        if old and (old[0] != b"100644" or relative.parts[0] == "snapshots"):
            raise ValueError(f"existing asset conflicts with {path}")
        changes.append(b"100644 " + oid + b"\t" + key + b"\0")
    if changes:
        git(repo, "update-index", "-z", "--index-info", data=b"".join(changes))
    return git(repo, "write-tree").decode().strip(), len(changes)


def publish(source_repo, revision, channel, temp, remote, apply):
    directory = export_pack(source_repo, revision, channel, temp)
    repo = temp / "asset.git"
    subprocess.run(["git", "init", "--quiet", "--bare", str(repo)], check=True)
    base = remote_tip(repo, remote)
    tree, count = build_tree(repo, base, directory)
    descriptors = list((directory / "catalogs" / channel / "translation").glob("*/*.json"))
    if len(descriptors) != 1:
        raise ValueError("expected one catalog for the selected firmware and channel")
    print(f"{revision[:12]} {channel}: {count} changed files, tree {tree}")
    print("assets/" + descriptors[0].relative_to(directory).as_posix())
    if not apply or not count:
        return base
    message = f"Publish {channel} X4 Pro menu packs from {revision[:12]}"
    parents = ["-p", base] if base else []
    commit = git(repo, "commit-tree", tree, *parents, "-m", message).decode().strip()
    # Explicit expected tip also catches deletion or creation during preparation.
    git(repo, "push", f"--force-with-lease={REF}:{base or ''}", remote, f"{commit}:{REF}")
    print(f"Published {commit} to {REF}")
    return commit


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="HEAD", help="firmware commit")
    parser.add_argument("--channel", choices=("rc", "stable"), required=True)
    parser.add_argument("--publish", action="store_true", help="make these files available to readers")
    args = parser.parse_args()
    revision = git(ROOT, "rev-parse", "--verify", "--end-of-options", args.source + "^{commit}").decode().strip()
    with TemporaryDirectory() as tmp:
        publish(ROOT, revision, args.channel, Path(tmp), REMOTE, args.publish)


if __name__ == "__main__":
    main()
