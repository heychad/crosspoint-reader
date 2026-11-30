"""Expose the mounted filesystem for read-only queries in the pinned X4 Pro SDK."""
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
TARGET = Path('libs/hardware/SDCardManager/include/SDCardManager.h')
PATCH = patcher.PATCH
ORIGINAL_SHA256 = 'a45ab54c3591350688887a85e8520dc138442bbc2c76e9abb83a90d2514b156b'
PATCHED_SHA256 = '1432c493efe422d9dedc05031a06b05fa3d888f767c9e824078850f12be2f039'
PATCH_SHA256 = patcher.PATCH_SHA256


def apply_patch(project_dir, expected_revision=patcher.SDK_REVISION):
    patcher.apply_patch(project_dir, expected_revision=expected_revision, target_path=TARGET, patch_path=PATCH,
                        original_sha=ORIGINAL_SHA256, patched_sha=PATCHED_SHA256, patch_sha=PATCH_SHA256)


if 'Import' in globals():
    if env['PIOENV'].startswith('x4pro'):  # noqa: F821
        apply_patch(env['PROJECT_DIR'])  # noqa: F821
