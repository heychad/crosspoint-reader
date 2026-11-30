"""Apply the hash-pinned X4 Pro SDMMC I/O monitor to the local FreeInk SDK."""
import hashlib
import os
from pathlib import Path
import subprocess

SDK_REVISION = 'de19f154ef0963879592f3baf6da68606122797c'
TARGET = Path('libs/hardware/SDCardManager/src/SdmmcBlockDevice.cpp')
PATCH = Path('scripts/freeink_patches/0006-crosspoint-2.1rc-sdk-compat.patch')
ORIGINAL_SHA256 = 'a9ef2558b94d0ff5690b0ab00b2e5ef8eb95a6723952d7d52d2bcafae17bcb20'
PATCHED_SHA256 = '3ceff0f3c6a678f5321ecb9b719001643d19a540694fc48f5d45ef12adf7b8b8'
PATCH_SHA256 = '79322e4029497f801d22b807e360de456ad928ed93ebf101d30090b926bb2b03'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def within(path, root):
    try:
        path.relative_to(root)
    except ValueError:
        return False
    return True


def apply_patch(project_dir, expected_revision=SDK_REVISION, *, target_path=TARGET, patch_path=PATCH,
                original_sha=ORIGINAL_SHA256, patched_sha=PATCHED_SHA256, patch_sha=PATCH_SHA256):
    project = Path(project_dir).resolve()
    sdk_path = project / 'freeink-sdk'
    sdk = sdk_path.resolve()
    target = sdk / target_path
    patch = project / patch_path
    if sdk_path.is_symlink() or not within(sdk, project):
        raise RuntimeError('FreeInk SDK must be inside this checkout')
    if not target.is_file() or not within(target.resolve(), sdk) or target.is_symlink():
        raise RuntimeError('Missing or escaping FreeInk SDMMC source')
    if not patch.is_file() or patch.is_symlink() or not within(patch.resolve(), project) or digest(patch) != patch_sha:
        raise RuntimeError('Missing or altered FreeInk SDMMC patch')
    process_env = os.environ.copy()
    process_env.pop('GIT_INDEX_FILE', None)
    root = subprocess.run(['git', 'rev-parse', '--show-toplevel'], cwd=sdk, env=process_env,
                          capture_output=True, text=True, check=True).stdout.strip()
    if Path(root).resolve() != sdk:
        raise RuntimeError('FreeInk SDK is not a separate checkout')
    rev = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=sdk, env=process_env,
                         capture_output=True, text=True, check=True).stdout.strip()
    if rev != expected_revision:
        raise RuntimeError('FreeInk SDK revision does not match the pinned revision')
    current = digest(target)
    if current not in (original_sha, patched_sha):
        raise RuntimeError('FreeInk SDMMC source contains unrecognized changes')
    apply = ['git', 'apply', '--include=' + str(target_path)]
    command = apply + ['--check']
    if current == patched_sha:
        command.append('--reverse')
    subprocess.run(command + [str(patch)], cwd=sdk, env=process_env, check=True, capture_output=True)
    if current == original_sha:
        subprocess.run(apply + [str(patch)], cwd=sdk, env=process_env, check=True)
        if digest(target) != patched_sha:
            raise RuntimeError('Unexpected patched FreeInk SDMMC source')


if 'Import' in globals():
    Import('env')  # noqa: F821 -- supplied by SCons
    if env['PIOENV'].startswith('x4pro'):  # noqa: F821
        apply_patch(env['PROJECT_DIR'])  # noqa: F821
