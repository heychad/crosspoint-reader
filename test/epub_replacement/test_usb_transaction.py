"""Interrupt every sector write of a USB replacement and reopen the FAT/exFAT volume."""
import importlib.util
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("stage_fixture", root / "test/sync_staging/test_real.py")
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
hal = fixture.hal
code = fixture.code.split("int main(int argc,char** argv){", 1)[0]
code = code.replace("HalFile openChecked(const char*,oflag_t);", "HalFile openChecked(const char*,oflag_t=O_RDONLY);")
code = code.replace("bool withStorageLock(bool (*)(void*),void*);", """
 bool withStorageLock(bool (*)(void*),void*);
 bool rename(const char* a, const char* b) { return SDCard.volume->rename(a,b); }
 bool remove(const char* p) { return SDCard.volume->remove(p); }
 bool ensureDirectoryExists(const char* p) { return SDCard.volume->exists(p) || SDCard.volume->mkdir(p,true); }
""")
code = code.replace("uint32_t creationTime();", "uint32_t firstCluster() const; size_t getName(char*,size_t); uint32_t creationTime();")
code += "\n" + hal.extract("uint32_t HalFile::firstCluster() const") + "\n" + hal.extract("size_t HalFile::getName(")
code += '\n#define Storage HalStorage::getInstance()\n' + (root / "src/network/UsbReplacement.cpp").read_text()
code += r"""
int main(int argc, char** argv) {
  assert(argc == 4);
  const bool fragmented=std::string(argv[2])=="fragmented";
  Disk disk; uint8_t scratch[512];
  if (std::string(argv[1]) == "exfat") {ExFatFormatter fmt; assert(fmt.format(&disk,scratch));}
  else {FatFormatter fmt; assert(fmt.format(&disk,scratch));}
  FsVolume volume; assert(volume.begin(&disk)); SDCard.volume = &volume;
  assert(volume.mkdir("/.crosspoint",true) && volume.mkdir("/Books",true));
  const std::string path = "/Books/My old book.epub", stage = protectedpaths::USB_UPLOAD_STAGE;
  const size_t cluster=volume.bytesPerCluster();
  const std::string old(fragmented ? 2*cluster+23 : 3755,'a'), next(fragmented ? 2*cluster+123 : 4773,'b'), progress = "/.crosspoint/progress.bin";
  auto put = [&](const std::string& p,const std::string& content) {
    auto f=volume.open(p.c_str(),O_RDWR|O_CREAT|O_TRUNC);
    assert(f && f.write(content.data(),content.size())==content.size() && f.sync() && f.close());
  };
  auto read = [&](const std::string& p) -> std::string {
    auto f=volume.open(p.c_str()); if(!f || f.isDirectory()) return {};
    std::string bytes(f.fileSize(),'\0'); if(f.read(bytes.data(),bytes.size())!=int(bytes.size())) return {};
    assert(f.close()); return bytes;
  };
  if(fragmented) {
    put(path,old.substr(0,cluster)); put(stage,next.substr(0,cluster));
    put("/occupied.bin",std::string(cluster,'x'));
    auto extend=[&](const std::string& p,const std::string& value) {
      auto f=volume.open(p.c_str(),O_RDWR);
      assert(f && f.seekEnd() && f.write(value.data()+cluster,value.size()-cluster)==value.size()-cluster);
      assert(f.sync() && f.seekSet(cluster) && f.read()>=0 && f.curCluster()!=f.firstCluster()+1 && f.close());
    };
    extend(path,old); extend(stage,next);
  } else {
    put(path,old); put(stage,next);
  }
  put(progress,"position and links");
  usbserial::replacement::FileId original;
  std::string folded = "/books/my OLD book.epub";
  assert(usbserial::replacement::resolveExisting(folded,original) && folded == path);
  const auto crc = crc32(0,reinterpret_cast<const uint8_t*>(next.data()),next.size());
  const int fail = std::stoi(argv[3]), start = disk.writes;
  if (fail >= 0) {disk.failAt = start+fail; disk.failStop = true;}
  bool ownsStage=true;
  const bool published = usbserial::replacement::install(path,original,next.size(),crc,ownsStage);
  if (fail < 0) {assert(published); std::printf("%d\n",disk.writes-start); }
  else {assert(disk.injected && !published);}
  SDCard.volume=nullptr; volume.end(); disk.dead=false; disk.failAt=-1; monitorFault=false;
  assert(volume.begin(&disk)); SDCard.volume=&volume;
  Storage.~HalStorage();
  new (&Storage) HalStorage();
  const bool recovered = usbserial::replacement::recover();
  const auto active=read(path), held=read("/.crosspoint/USBRPL.OLD"), staged=read(stage);
  if (!(active==old || active==next || held==old)) {
    std::fprintf(stderr,"lost original and active path: %s write %d held=%zu staged=%zu\n",argv[1],fail,held.size(),staged.size());
    return 3;
  }
  if(recovered) assert(active==old || active==next);
  if(published) assert(active==next && held.empty());
  const bool again = usbserial::replacement::recover();
  assert(again==recovered);
  put("/post-restart.bin",std::string(4*cluster,'z'));
  const auto reread=read(path);
  assert(reread==old || reread==next || read("/.crosspoint/USBRPL.OLD")==old);
  if(recovered) assert(reread==active);
  assert(read(progress)=="position and links");
  if(!recovered) std::fprintf(stderr, "retained %s %d current=%zu backup=%zu stage=%zu intent=%zu draft=%zu\n",
     argv[1], fail, active.size(), held.size(), staged.size(), read("/.crosspoint/USBRPL.ACT").size(), read("/.crosspoint/USBRPL.JRN").size());
  if(fail>=0) std::puts(recovered?"recovered":"retained");
}
"""
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    for name in ("HalStorage.h", "Memory.h"):
        (tmp / name).write_text("#pragma once\n")
    (tmp / "HostCompat.h").write_text("class __FlashStringHelper;\ninline unsigned long millis(){return 1;}\n")
    (tmp / "test.cpp").write_text(code)
    includes = [tmp, root / "lib/hal", hal.dependency / "src", root / "src/network", root / "src/network/sync",
                root / "test/usb_serial/stubs", root / "test/sync_staging/stubs", root / "src", root / "src/activities/reader", root / "lib/FsHelpers",
                root / "lib/Serialization"]
    subprocess.run([os.environ.get("CXX","c++"),*hal.flags,*shlex.split(os.environ.get("CXXFLAGS","")),
                    "-include",str(tmp/"HostCompat.h"),*["-I"+str(p) for p in includes],str(tmp/"test.cpp"),
                    *map(str,hal.files),"-lz","-o",str(tmp/"test")],check=True)
    for fs in ("fat","exfat"):
        for layout in ("short", "fragmented"):
            command = [str(tmp / "test"), fs, layout]
            writes = int(subprocess.check_output([*command, "-1"], text=True))
            results = [subprocess.check_output([*command, str(n)], text=True).strip() for n in range(writes)]
            resumed = results.count("recovered")
            retained = results.count("retained")
            assert resumed > 0 and resumed + retained == writes
            print(f"{fs} {layout}: {writes} power cuts; {resumed} resumed, {retained} retained for recovery")
