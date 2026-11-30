"""Exercise the firmware queue with the patched SdFat volume and real remounts."""
import importlib.util
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('outbox_hal', ROOT / 'test/storage_fence_integration/test_hal_real.py')
hal = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hal)
lookup = hal.extract('HalStorage::PathStatus HalStorage::lookupPath(').replace('!SDCard.ready() || ', '').replace(
    'SDCard.open("/")', 'openBatchRoot()')
read = hal.extract('bool HalStorage::readFileToString(')
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    events = (ROOT / 'src/util/PluginEvents.cpp').read_text()
    start = events.index('    size_t pos = 0;', events.index('void drain('))
    stop = events.index('    if (pos && !pluginoutbox::acknowledge', start)
    (tmp / 'DrainCursor.inc').write_text(events[start:stop])
    (tmp / 'Disk.h').write_text(hal.disk)
    (tmp / 'hal.cpp').write_text('#include <HalStorage.h>\n#include <CheckedStoragePath.h>\n#include <Memory.h>\n'
                                 '#include <cstring>\n#define LOG_ERR(...)\n#define MALLOC_CAP_8BIT 1\n'
                                 'size_t heap_caps_get_largest_free_block(int){ return 65536; }\n' + lookup + '\n' + read)
    (tmp / 'HostCompat.h').write_text('class __FlashStringHelper;\ninline unsigned long millis(){static unsigned long t=1;return t++;}\n')
    cmd = [os.environ.get('CXX', 'c++'), *hal.flags, '-U__ARM_FEATURE_UNALIGNED',
           *shlex.split(os.environ.get('CXXFLAGS', '')), '-include', str(tmp / 'HostCompat.h'),
           '-I', str(tmp), '-I', str(ROOT / 'test/completion_journal_real/stubs'), '-I', str(ROOT / 'lib/hal'),
           '-I', str(ROOT / 'lib/Memory'), '-I', str(ROOT / 'lib/Serialization'), '-I', str(ROOT / 'test/book_reading_stats_atomic/stubs'), '-I', str(ROOT / 'src/util'), '-I', str(hal.dependency / 'src'),
           str(Path(__file__).with_name('outbox.cpp')), str(tmp / 'hal.cpp'), str(ROOT / 'src/util/PluginOutbox.cpp'),
           *map(str, hal.files), '-o', str(tmp / 'outbox')]
    subprocess.run(cmd, check=True)
    subprocess.run([str(tmp / 'outbox')], check=True)
