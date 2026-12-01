"""Exercise upload cache invalidation against the pinned FAT and exFAT drivers."""
import importlib.util
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("staging_real", root / "test/sync_staging/test_real.py")
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
hal = fixture.hal
code = fixture.code.split("int main(int argc,char** argv){", 1)[0]
code = "bool failAllocation = false;\n" + code.replace("return std::make_unique<T>(std::forward<A>(args)...);", "if (failAllocation) return {}; return std::make_unique<T>(std::forward<A>(args)...);")
needle = "bool withStorageLock(bool (*)(void*),void*);"
assert needle in code
code = code.replace(needle, needle + """
 bool remove(const char* p) { mutationFence.mutationAttempt(); return SDCard.volume->remove(p); }
 bool removeDir(const char* p) { mutationFence.mutationAttempt(); auto d = SDCard.volume->open(p);
   if (!d || !d.isDirectory()) return false;
   for (auto e = d.openNextFile(); e; e = d.openNextFile()) {
     char name[128]; if (!e.getName(name, sizeof(name)) || !e.close()) return false;
     if (!SDCard.volume->remove((std::string(p) + "/" + name).c_str())) return false;
   }
   return d.close() && SDCard.volume->rmdir(p); }
""")
code += '\n#define Storage HalStorage::getInstance()\n' + (root / "src/util/EpubReplacementCache.cpp").read_text()
code += r"""
int main(int argc, char** argv) {
  assert(argc == 3);
  Disk disk;
  uint8_t scratch[512];
  if (std::string(argv[1]) == "exfat") {
    ExFatFormatter formatter; assert(formatter.format(&disk, scratch));
  } else {
    FatFormatter formatter; assert(formatter.format(&disk, scratch));
  }
  FsVolume volume;
  assert(volume.begin(&disk)); SDCard.volume = &volume;
  assert(epubcache::clearDerived("/absent"));
  assert(volume.mkdir("/cache/html", true) && volume.mkdir("/cache/sections", true));
  const auto put = [&](const std::string& path) {
    auto f = volume.open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY);
    assert(f && f.write(path.data(), path.size()) == path.size() && f.sync() && f.close());
  };
  const char* saved[] = {"progress.bin", "links.bin", "links.bin.prev", "bookmark.bin", "clippings.txt",
    "reading_stats_off", "stats_v5.bin", "reader_prefs.json", "dictionary_history.txt", "future-plugin.dat",
    "thumb_notes.bmp", "img_0_mine.jpg"};
  for (auto name : saved) put(std::string("/cache/") + name);
  for (auto name : {"book.bin", "css_rules.cache.bak", "html/1.html", "sections/1.bin", ".items.bin",
                    "thumb_270.bmp", "cover_original_crop.bmp", "img_0_1.JPEG"})
    put(std::string("/cache/") + name);
  for (unsigned i = 0; i < 35; ++i) put("/cache/img_5_" + std::to_string(i) + ".pxc");
  const std::string scenario = argv[2];
  if (scenario == "type") assert(volume.mkdir("/cache/cover_original.bmp", true));
  if (scenario == "allocation") failAllocation = true;
  if (scenario.starts_with("fault-")) disk.failReadAt = disk.reads + std::stoi(scenario.substr(6));
  const bool cleared = epubcache::clearDerived("/cache");
  if (scenario.starts_with("fault-")) assert(disk.injectedRead);
  if (scenario == "type" || scenario == "allocation" || disk.injectedRead) assert(!cleared);
  else assert(cleared);
  disk.failReadAt = -1; failAllocation = false;
  SDCard.volume = nullptr; volume.end(); assert(volume.begin(&disk)); SDCard.volume = &volume;
  for (auto name : saved) {
    const auto path = std::string("/cache/") + name;
    auto f = volume.open(path.c_str()); char bytes[64];
    assert(f && f.fileSize() == path.size() && f.read(bytes, path.size()) == int(path.size()));
    assert(std::string(bytes, path.size()) == path && f.close());
  }
  if (cleared) assert(!volume.exists("/cache/book.bin") && !volume.exists("/cache/html") &&
    !volume.exists("/cache/sections") && !volume.exists("/cache/img_5_34.pxc"));
}
"""
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    (tmp / "Memory.h").write_text("#pragma once\n")
    (tmp / "HalStorage.h").write_text("#pragma once\n")
    (tmp / "HostCompat.h").write_text("class __FlashStringHelper;\ninline unsigned long millis(){return 1;}\n")
    (tmp / "test.cpp").write_text(code)
    includes = [tmp, root / "lib/hal", hal.dependency / "src", root / "src/network/sync", root / "src",
                root / "test/sync_staging/stubs", root / "src/activities/reader", root / "src/util",
                root / "lib/FsHelpers", root / "lib/Serialization"]
    subprocess.run([os.environ.get("CXX", "c++"), *hal.flags, *shlex.split(os.environ.get("CXXFLAGS", "")),
                    "-include", str(tmp / "HostCompat.h"), *["-I" + str(p) for p in includes],
                    str(tmp / "test.cpp"), *map(str, hal.files), "-o", str(tmp / "test")], check=True)
    for filesystem in ("fat", "exfat"):
        for scenario in ("normal", "allocation", "type", *(f"fault-{i}" for i in range(1, 25))):
            subprocess.run([str(tmp / "test"), filesystem, scenario], check=True)
print("Preserved reading state across 54 FAT/exFAT upload-cache scenarios")
