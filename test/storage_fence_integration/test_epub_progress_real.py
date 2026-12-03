"""Interrupt EPUB position saves at the SdFat block-device boundary."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

import test_perbook_atomic_real as perbook


def main():
    hal = perbook.hal
    code = perbook.code[:perbook.code.index('class PersistableStoreBase')]
    code = code.replace('bool isDirectory()const;', 'bool isDirectory()const;bool hasError()const;'
                        'bool isUnallocatedEmpty()const;')
    code = code.replace('bool settingsChainEligible(const char*);', 'bool settingsChainEligible(const char*);'
                        'bool settingsSingleClusterEligible(const char*);')
    code += '\n'.join(hal.extract(signature) for signature in (
        'bool HalFile::hasError()', 'bool HalFile::isUnallocatedEmpty()',
        'bool HalStorage::settingsSingleClusterEligible('))
    code += '\n#include "ProgressFile.cpp"\n#include "EpubSavedPosition.cpp"\n'
    begin = perbook.code.index('void mount(FsVolume&')
    code += perbook.code[begin:perbook.code.index('bool save(int value)', begin)]
    code += r'''
bool save(unsigned page, bool protect = true) {
  const uint8_t bytes[] = {1, 0, static_cast<uint8_t>(page), 0, 60, 0, 7, 0, 0, 0};
  return protect ? ProgressFile::writeEpubAtomic("/book", bytes, sizeof(bytes))
                 : ProgressFile::writeAtomic("/book", bytes, sizeof(bytes));
}

unsigned page() {
  progress_record::Fields pos;
  assert(epubposition::load("/book", pos) == epubposition::Result::Loaded);
  assert(pos.spineIndex == 1 && pos.pageCount == 60 && pos.visibleTextOffset == 7);
  return pos.pageNumber;
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const bool exfat = std::string(argv[1]) == "exfat";
  Disk baseline;
  uint8_t scratch[512];
  if (exfat) {
    ExFatFormatter formatter;
    assert(formatter.format(&baseline, scratch));
  } else {
    FatFormatter formatter;
    assert(formatter.format(&baseline, scratch));
  }
  FsVolume vol;
  mount(vol, baseline);
  assert(vol.mkdir("/book"));
  assert(save(17, false) && page() == 17);
  unmount(vol);
  for (const bool withPrevious : {false, true}) {
    if (withPrevious) {
      mount(vol, baseline);
      assert(save(16) && save(17) && page() == 17);
      unmount(vol);
    }
    for (const bool stop : {false, true}) {
      unsigned injected = 0, recovered = 0, declinedRetry = 0;
      for (int fault = -1; fault < 128; ++fault) {
        Disk disk = baseline;
        mount(vol, disk);
        disk.writes = 0;
        disk.failAt = fault;
        disk.failStop = stop;
        const bool saved = save(18);
        const bool failed = disk.injected;
        unmount(vol);
        mount(vol, disk);
        const auto resumed = page();
        assert(resumed == 17 || resumed == 18);
        if (!vol.exists("/book/progress.bin")) {
          assert(resumed == 17 && vol.exists("/book/progress.bin.prev"));
          ++recovered;
        }
        if (saved || !failed) {
          assert(resumed == 18);
          auto native = vol.open("/book/progress.bin", O_RDONLY);
          assert(native && native.fileSize() == 10 && native.close());
        }
        const bool retried = save(19);
        unmount(vol);
        mount(vol, disk);
        const auto afterRetry = page();
        if (retried) assert(afterRetry == 19);
        else {
          assert(afterRetry == resumed || afterRetry == 19);
          ++declinedRetry;
        }
        unmount(vol);
        if (failed) ++injected;
        if (fault >= 0 && !failed) break;
      }
      assert(injected > 0 && injected < 128 && recovered > 0);
      std::printf("%s: %u faults, %u recoveries from previous, %u declined retries (prior backup=%d, power loss=%d)\n",
                  argv[1], injected, recovered, declinedRetry, withPrevious, stop);
    }
  }
}
'''
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        (tmp / 'test.cpp').write_text(code)
        (tmp / 'HalStorage.h').write_text('#pragma once\n')
        (tmp / 'Logging.h').write_text('#pragma once\n#define LOG_ERR(...) ((void)0)\n')
        (tmp / 'HostCompat.h').write_text(
            'class __FlashStringHelper;\ninline unsigned long millis(){static unsigned long t=1;return t++;}\n')
        root = perbook.ROOT
        command = [os.environ.get('CXX', 'c++'), *hal.flags, *shlex.split(os.environ.get('CXXFLAGS', '')),
                   '-U__ARM_FEATURE_UNALIGNED', '-include', str(tmp / 'HostCompat.h'),
                   '-I', str(tmp), '-I', str(root / 'lib/hal'), '-I', str(root / 'src/activities/reader'),
                   '-I', str(root / '.pio/libdeps/x4pro/ArduinoJson/src'), '-I', str(hal.dependency / 'src'),
                   str(tmp / 'test.cpp'), *map(str, hal.files), '-o', str(tmp / 'test')]
        subprocess.run(command, check=True)
        for filesystem in ('fat', 'exfat'):
            subprocess.run([str(tmp / 'test'), filesystem], check=True)


if __name__ == '__main__':
    main()
