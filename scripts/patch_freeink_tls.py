"""Verify explicitly configured CA/hostname checks in the pinned FreeInk SDK."""
import importlib.util
from pathlib import Path

if 'Import' in globals():
    Import('env')  # noqa: F821 -- supplied by SCons
    ROOT = Path(env['PROJECT_DIR'])  # noqa: F821
else:
    ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('patch_freeink_sdmmc', ROOT / 'scripts/patch_freeink_sdmmc.py')
patcher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(patcher)
TARGET = Path('libs/network/SecureNet/src/SecureClient.cpp')
PATCH = patcher.PATCH
ORIGINAL_SHA256 = 'd2c264bc2d235287f67cfcd550a71e4d7b6bee170c118cb6a646158cd8c3439f'
PATCHED_SHA256 = '6ffae18760fc0e889b4a4a5f4762f200e36dc8d6b150f487baf958ab9ec77f7f'
PATCH_SHA256 = patcher.PATCH_SHA256


def apply_patch(project_dir, expected_revision=patcher.SDK_REVISION):
    patcher.apply_patch(project_dir, expected_revision=expected_revision, target_path=TARGET, patch_path=PATCH,
                        original_sha=ORIGINAL_SHA256, patched_sha=PATCHED_SHA256, patch_sha=PATCH_SHA256)


if 'Import' in globals():
    if env['PIOENV'].startswith('x4pro'):  # noqa: F821
        apply_patch(env['PROJECT_DIR'])  # noqa: F821
