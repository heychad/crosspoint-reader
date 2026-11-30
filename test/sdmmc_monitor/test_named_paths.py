"""Exercise X4 Pro public path operations against the pinned SD manager."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SDK = ROOT / 'freeink-sdk'
SD = Path('libs/hardware/SDCardManager')
STUB = SD / 'test/host/stubs/SdFat.h'
PATCH = ROOT / 'scripts/freeink_patches/0006-crosspoint-2.1rc-sdk-compat.patch'

# Assemble the tested SDK from its Git pin, even in a checkout with no PlatformIO build.
with tempfile.TemporaryDirectory() as directory:
    sdk = Path(directory)
    files = [SD / 'include/SDCardManager.h', SD / 'src/SDCardManager.cpp']
    files.extend(p.relative_to(SDK) for p in (SDK / SD / 'test/host/stubs').rglob('*') if p.is_file())
    for file in files:
        (sdk / file).parent.mkdir(parents=True, exist_ok=True)
        original = subprocess.check_output(['git', '-C', str(SDK), 'show', 'HEAD:' + str(file)])
        (sdk / file).write_bytes(original)
    subprocess.run(['git', 'init', '-q'], cwd=sdk, check=True)
    subprocess.run(['git', 'apply', *['--include=' + str(file) for file in [*files[:2], STUB]], str(PATCH)],
                   cwd=sdk, check=True)
    cmd = [os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
           *shlex.split(os.environ.get('CXXFLAGS', '')), '-DFREEINK_DEVICE_X4PRO=1',
           '-I' + str(sdk / SD / 'test/host/stubs'), '-I' + str(sdk / SD / 'include'),
           '-I' + str(SDK / SD / 'src'), str(Path(__file__).with_name('named_paths.cpp')),
           str(sdk / files[1]), '-o', str(sdk / 'test')]
    subprocess.run(cmd, check=True)
    subprocess.run([str(sdk / 'test')], check=True)
