"""
PlatformIO post: script: apply CrossPoint's SdFat patches via `git apply`.

The patches in `scripts/sdfat_patches/` make USE_SEPARATE_FAT_CACHE
overridable, invalidate the sector cache after a failed read, and write the
FAT cache before the data cache on sync, preserve exFAT file metadata after a failed sync while the handle remains open, preserve LFN lookup and directory-iteration read errors, and
provide scoped FAT and exFAT directory checks, avoid null-pointer arithmetic in
cached FAT reads, use unsigned exFAT name-hash arithmetic, and terminate
allocation searches on full exFAT volumes. The mounted volume also supports
a read-only check for enough free clusters to publish a journal. These patches
target SdFat 2.3.1 only.

Unlike JPEGDEC, SdFat is a registry dependency of the SDK, so the script
patches only the copy that the current environment actually builds:
  * the target must live under this project's `.pio/libdeps/<env>/`
  * `library.properties` must say version 2.3.1
  * each target file must hash to the reviewed upstream or patched bytes
Any mismatch fails the build instead of compiling an unreviewed cache.
Upgrading SdFat therefore requires re-reviewing the patches and hashes.

All patches are checked before any file is changed, and already-patched
files are left untouched so incremental builds do not recompile SdFat.
"""

import hashlib
import os
from pathlib import Path
import subprocess


# Reviewed upstream and patched bytes. A dependency upgrade requires re-review.
PATCHES = (
    ("0001-invalidate-failed-cache-fill.patch", "src/common/FsCache.cpp",
     "ba4f99dd660c7c6a747b20abcf11354379aa689115d1ee1ad1cf9577706a67bb",
     "f46a551f97c674ab00c9c25385af7c370a776725f17e14502fcc357858f583da"),
    ("0002-allow-separate-fat-cache-override.patch", "src/SdFatConfig.h",
     "7889975cad262158e1623c873730210c41c55c2198830d668952b82e588ff7cc",
     "32104db82acc857b70c7fe20740afbffa9f7dee0a7c685c106febfa989fdbe77"),
    ("0058-fat-allocation-room.patch", "src/FatLib/FatPartition.h",
     "fb91c81beac2779a0d4b08e886a5fefdf8062b8ad422ccec4e178ae4e88b72e5",
     "ea9de7c98278dc5e416d0fb1b46f6398d4dcd9d8acf23ec6586cad3bf4f3b6e6"),
    ("0004-preserve-lfn-read-errors.patch", "src/FatLib/FatFileLFN.cpp",
     "e7a13328625505c5f2c18279087a36d90b308bc7c97513371a6ce14884026be2",
     "e5506cfd44e2776482404d3e378a458538aa9debd3d8a2640c42728b56f846ac"),
    ("0007-fatfile-strict-lookup.patch", "src/FatLib/FatFile.h",
     "42355cd5bf5dc6e37b13931922e029a7c2a64bc409e7b3e56b632021ee925644",
     "ff8d84261de125aab6f89c100475f771cd8abc4783a2789fbd531c8a8a891a84"),
    ("0008-fsfile-strict-lookup.patch", "src/FsLib/FsFile.h",
     "4c77e48772c707876f56c48ab71dbfb0b66f4de12375ead237c8d929d7755126",
     "483f37e0df9bbbcf58117c9044708d36b8773bd02beaa3f3de7f6543a83f77cc"),
    ("0010-exfat-strict-header.patch", "src/ExFatLib/ExFatFile.h",
     "a0863afa1035a8dd799e8d17899a62369f9b50b3916a197ce99504ba3cb8ab13",
     "2c9052a915907aa4f7761d5e82e56325ee409155da28059a85e96c958b61b597"),
    ("0011-exfat-strict-scan.patch", "src/ExFatLib/ExFatFile.cpp",
     "ebcdb4c15e9200caf15a93095a37428d987e96da0f85733104550373ce6f0aa0",
     "9456431e4472a13243e7053609eb18a7ad53c952380503bea6142e6f9e89252d"),
    ("0065-exfat-checked-sync-and-checksum.patch", "src/ExFatLib/ExFatFileWrite.cpp",
     "439e1fe566bc04c8e53962eeb8bdd91c89d5358cfff20bcf8be90c742e683ea4",
     "abc055ddb7a3f0fdbd6c21cbb90acba1d8bd307cb155f0d735fa46d74601e8c3"),
    ("0017-fat-source-bounded-chain.patch", "src/FatLib/FatFile.cpp",
     "c1757a57ea134df2aab650d2db109b7d731f66cf309e5a070a9b50667c258948",
     "3c0aca0fd4e9aa47553c88f91b9e85df1fcae450336d86c841183f45705dcbf9"),
    ("0054-exfat-unsigned-name-hash.patch", "src/ExFatLib/ExFatName.cpp",
     "65b68473f51e97820fa6fd477addc14c247810902e3b77b5a4fe69849a6988a8",
     "413552937ce1806b04177bc12c25d9e54a1a1da7cf2ba49615a25914cd3f99d9"),
    ("0061-exfat-allocation-room.patch", "src/ExFatLib/ExFatPartition.h",
     "7d542a80c4e68c52ec1c53b349e72d3fa8a271c18a02d28332a3d75aff9fef04",
     "ee13e8ecdb3c0847761ef25cd334d68f5932990c216e31da0b4bc48e04f3b7a4"),
    ("0062-volume-allocation-room.patch", "src/FsLib/FsVolume.h",
     "42e3c1190604325e06f49c6b5ba195a36ecb44810303bf515da47b4a26a5dfd1",
     "b7509f550794c1673044c2495b1b752dbc0ca2d8fcbba181ee97593cc8c710a5"),
    ("0057-exfat-stop-at-full-bitmap.patch", "src/ExFatLib/ExFatPartition.cpp",
     "50f5d03be0f0f6c282bbbecd5b1d20c76c1ee095850c057394e977689f77aa3b",
     "4861b9435a01d048192df03cc8a83444192e3be577f5a23a8bd96e544c98fb12"),
    ("0026-fat-partition-strict-eoc.patch", "src/FatLib/FatPartition.cpp",
     "36163b3dc4ee985da9a6c6fb99b635fb5b63255d35fa5b3ccc1778db1534c0fe",
     "07f1656abc18b97cceb66913eac49212d354a4858c9e7d1450333431686d70ab"),
)

MIGRATIONS = {
    "src/ExFatLib/ExFatFileWrite.cpp": {
        "2f78988a33c5c3a828a287b239847db1d313882e1f5fc8fed21d94890dec24b3":
            "0066-exfat-checksum-from-sync-fix.patch",
    },
    "src/FsLib/FsVolume.h": {
        "b5531dabc0328db1b462f3854f4a35cb934e9db460dedf0f848670a5c19f1d1e":
            "0063-widen-volume-allocation-room.patch",
    },
    "src/FatLib/FatPartition.h": {
        "97c58360d50f6cd41ed4a1af8e91b7545d6285956cb5ffb3376ce543fb38e8be":
            "0059-fat-room-from-test73.patch",
        "10d66a5d2424ed9c6919a9dc65305ebd5854170bdeea29f4b7c70f57bee929af":
            "0060-fat-room-from-initial-cache.patch",
    },
    "src/FatLib/FatFile.cpp": {
        "99ba6f0f3ecedfe1818db4af7d234e6c25ea1c06172b4e688d5a772abbcaaadc":
            "0064-fat-directory-entry-read-errors.patch",
        "7c09e58a72ee9472f72ea15d36164e243813f17407443fc73e886f0a3b72e7ce":
            "0055-fat-clipping-chain.patch",
        "6e22cddac127b6fd0acdebb1c4a7e5bb48f24d57d855f0bc1345fc0246aba2f6":
            "0053-fat-cached-read-null-pointer.patch",
        "a3eced090c0a4f5dfb370bf6056a7f52d1b46940b5103102569443b3da225c51":
            "0051-fat-move-larger-chain.patch",
        "8384806cf747bf68ae5268863830c99dadb2b562dd02fe5973a3a03022030c0f":
            "0031-fat-source-settings-chain.patch",
        "c30bfec7874a1c768604478196a78a8916870bbee62eeefa1b97067355aabe5d":
            "0027-fat-source-strict-eoc.patch",

        "cbe7fc25f8a5cdf424697804bfd4ed170027d0f21543bdc1a9dfd7fd89aae457":
            "0024-fat-source-settings-cluster.patch",
    },
    "src/FatLib/FatFileLFN.cpp": {
        "7aa833b48168d6f102babd0f0804fc3a6206c60e211ccf117f12ff3273992c84":
            "0005-upgrade-lfn-create-guard.patch",
        "69da34b4283eb63603404f0c3ecfa3d73ab8210cba9d341596cd1750a3c19919":
            "0006-enable-strict-fat-lookup.patch",
    },
    "src/FatLib/FatFile.h": {
        "f7e5c8d52debfa5b8581cc5da80d4336d3c563cd19b9b173fd647cad99713e6a":
            "0036-fat-move-entry.patch",
        "62754161d29a82ebb494f6b465f076f5ede05d35b1967da8cb9b127796e2f1fe":
            "0040-move-entry-from-0030-fat-header-settings-chain.patch",
        "dc07c47d649314aa058955a0564e0e29ff42d233f08a58f0f4a0b4e07387f7bd":
            "0041-move-entry-from-0020-fat-header-settings-cluster.patch",

        "ec69d17ea1acae4b153099f3c4f5d142a536e41987a8872c09eb8378667724f8":
            "0042-move-entry-from-0013-fatfile-bounded-chain.patch",
    },
    "src/FsLib/FsFile.h": {
        "003cd1432cbbdb5ccaad189ce0eee446e0ea5ce219e1c8a5b8f88fa57df3c805":
            "0038-fs-move-entry.patch",
        "f01c7594c9ebde562bab35ea90c7e946e23f141f2eed958cd2a317a348e13c00":
            "0047-move-entry-from-0032-fs-header-settings-chain.patch",
        "36c47655281a70a46eb2e4717d5c6d399bacf9522b7a4aa2c8fa3218facbbd06":
            "0048-move-entry-from-0021-fs-header-settings-cluster.patch",

        "e72a825f134494e240ee85f3406949dd45e5562de7de9ff0afa2f84d536897b6":
            "0049-move-entry-from-0018-fsfile-prior-bounded-chain.patch",
        "1763b25f564226de9886e25efefa4b6d74bb6280550b1d891d6d752caa9305e6":
            "0050-move-entry-from-0014-fsfile-bounded-chain.patch",
    },
    "src/ExFatLib/ExFatFile.h": {
        "1dd6ec99291b7c956f9819cbb0543d364fb10575edcb61b427aee9dba3014aef":
            "0037-exfat-move-entry.patch",
        "91e24d17f84c9226e0fafc80b92b1d30128e7019581a4058be52ab08e67151ea":
            "0043-move-entry-from-0033-exfat-header-settings-chain.patch",
        "11b0189f631a70b33800b506d16194f0a3de5f4c0af090549e0e050f24aba08b":
            "0044-move-entry-from-0028-exfat-header-bitmap-check.patch",
        "9fb9de05d16ccb2e71137a2a438bed927bc7dd1a224521980270b6b7203ec188":
            "0045-move-entry-from-0022-exfat-header-settings-cluster.patch",

        "a6e2641cf08e28c3ea03b8d56d0d14633bfacebef2844c7d9189caad9f33cccc":
            "0046-move-entry-from-0015-exfat-header-bounded-chain.patch",
    },
    "src/ExFatLib/ExFatFile.cpp": {
        "ac9f77b4824e0ef4b65aa3169b4db3730fd263e870b8422062634985fbf77dce":
            "0056-exfat-clipping-chain.patch",
        "fc548634c76ba8078d99222ff41f5d3b3e373fb3b4635a67c52904cf19f9edbb":
            "0052-exfat-move-larger-chain.patch",
        "46c066263885e61c5a0482dc3509df5bace79f089ad38a9378b1f82e551b0a4e":
            "0034-exfat-source-settings-chain.patch",
        "82457f4546982f3ab075d99c50fa2d63116c9e83f111a78d6a276ae5a5ccfede":
            "0029-exfat-source-bitmap-check.patch",
        "2a0e7b2dbc716d89c2ee9c54b0658ef79b0757fc824b7d4a3adc55a933bdf4ec":
            "0023-exfat-source-settings-cluster.patch",

        "927452f417c657b0c6ec593b805e72b5121080d6719ebd1650b3941a30602703":
            "0019-exfat-prior-bounded-chain.patch",
        "37e029d11544dacdd13790fead896fe5a246190e7a93c7b24426fdffc7998fdd":
            "0016-exfat-source-bounded-chain.patch",
    },
}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def is_within(path, root):
    # Path.is_relative_to() needs Python 3.9; the documented minimum is 3.8.
    try:
        path.relative_to(root)
        return True
    except ValueError:
        return False


def apply_patches(project_dir, dependency_dir):
    project = Path(project_dir).resolve()
    dependency = Path(dependency_dir).resolve()
    workspace = project / ".pio"
    if workspace.is_symlink():
        mount = project / ".git" / "x4-build-space" / "mount"
        if mount.resolve() != mount or not os.path.ismount(mount) or workspace.resolve() != mount / ".pio":
            raise RuntimeError("Unexpected PlatformIO workspace link")
        workspace = mount / ".pio"
    local_root = workspace / "libdeps"
    if not is_within(dependency, local_root):
        raise RuntimeError("SdFat must be inside this project's .pio/libdeps")
    properties = dependency / "library.properties"
    targets = [properties] + [dependency / patch[1] for patch in PATCHES]
    for target in targets:
        if not is_within(target.resolve(), dependency) or not target.is_file():
            raise RuntimeError("Missing or escaping SdFat patch target: " + target.name)
    if "version=2.3.1" not in properties.read_text().splitlines():
        raise RuntimeError("SdFat patches require version 2.3.1")

    # Archive dependencies must not discover the enclosing application Git repo.
    process_env = {key: os.environ[key] for key in ("HOME", "PATH", "TMPDIR", "LANG") if key in os.environ}
    process_env.update(GIT_CEILING_DIRECTORIES=str(dependency.parent),
                       GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
    pending = []
    for name, relative, upstream, patched in PATCHES:
        target = dependency / relative
        current = digest(target)
        migrations = MIGRATIONS.get(relative, {})
        if current not in (upstream, patched) and current not in migrations:
            raise RuntimeError("Unrecognized SdFat source: " + relative)
        patch_name = migrations.get(current, name)
        patch = project / "scripts" / "sdfat_patches" / patch_name
        # Validate the entire set before changing any dependency files.
        command = ["git", "apply", "--check"]
        if current == patched:
            command.append("--reverse")
        result = subprocess.run(command + [str(patch)], cwd=dependency,
                                env=process_env, capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError("SdFat patch does not apply: " + name + "\n" + result.stderr)
        if current != patched:
            pending.append((patch, target, patched))
    for patch, target, expected in pending:
        subprocess.run(["git", "apply", str(patch)], cwd=dependency, env=process_env, check=True)
        if digest(target) != expected:
            raise RuntimeError("Unexpected patched SdFat source: " + target.name)
        print("Applied SdFat patch: " + patch.name)


def patch_selected_dependency(env):
    # PioArduino's SDK-only pass clears lib_deps; the later app pass resolves them.
    if env.get("ARDUINO_LIB_COMPILE_FLAG") == "Build":
        return
    # A post: script sees the resolved library builders on the first build too.
    selected = [builder for builder in env.GetLibBuilders()
                if builder.name == "SdFat" and builder.is_dependent]
    if len(selected) != 1:
        raise RuntimeError("Expected exactly one selected SdFat dependency")
    dependency = Path(selected[0].path).resolve()
    environment_root = Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env["PIOENV"]
    if not is_within(dependency, environment_root.resolve()):
        raise RuntimeError("SdFat is outside the selected environment's dependencies")
    apply_patches(env["PROJECT_DIR"], dependency)


if "Import" in globals():
    Import("env")  # noqa: F821 -- supplied by SCons
    patch_selected_dependency(env)  # noqa: F821
