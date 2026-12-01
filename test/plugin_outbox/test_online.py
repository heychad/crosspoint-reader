"""Compile the firmware's Wi-Fi polling, activity guards, and retry loop with deterministic I/O."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
FUNCTIONS = [
    ('src/util/PluginEvents.cpp', 'void drain(GfxRenderer*', 'drain'),
    ('src/network/CrossPointWebServer.cpp', 'bool CrossPointWebServer::idleForPluginDelivery()', 'web_idle'),
    ('src/activities/ActivityManager.cpp', 'bool ActivityManager::allowsOnlinePluginDelivery()', 'activity_idle'),
    ('src/main.cpp', 'static void pollOnlinePluginEvents(', 'poll'),
]
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    for file, signature, name in FUNCTIONS:
        source = (ROOT / file).read_text()
        start = source.index(signature)
        end = source.index('\n}', start) + 2
        (tmp / (name + '.inc')).write_text(source[start:end] + '\n')
    exe = tmp / 'online'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-I', str(tmp),
                    str(Path(__file__).with_name('online.cpp')), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
