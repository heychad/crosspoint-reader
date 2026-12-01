"""Run the firmware's pack settings callbacks with simulated picker and dialog replies."""
from pathlib import Path
import os
import subprocess
import tempfile

directory = Path(__file__).resolve().parent
root = directory.parents[1]
settings = root / 'src/activities/settings/HyphenationPacksActivity'
with tempfile.TemporaryDirectory() as folder:
    tmp = Path(folder)
    body = []
    for ext in ('h', 'cpp'):
        source = settings.with_suffix('.' + ext).read_text().splitlines()
        body.extend(line for line in source if not line.startswith(('#include', '#pragma once')))
    (tmp / 'settings.inc').write_text('\n'.join(body))
    exe = tmp / 'settings'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-I', str(tmp), '-I', str(root / 'lib/HyphenationPack'),
                    str(directory / 'SettingsFlow.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
