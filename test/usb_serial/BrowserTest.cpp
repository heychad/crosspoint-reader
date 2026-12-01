#include <Arduino.h>
#include <CrossPointSettings.h>
#include <HalStorage.h>
#include <Logging.h>
#include <UsbSerialBrowser.h>

#include <cassert>
using usbserial::Event;
namespace {
std::string list(std::string path) { return "CMNDA" + std::string{static_cast<char>(path.size()), '\0'} + path; }
Event send(std::string bytes, bool home = true, bool reader = false) {
  logSerial.input += bytes;
  return usbserial::poll(home, reader);
}
std::array<uint8_t, 32> entry(const char* sfn, bool directory, unsigned bytes) {
  std::array<uint8_t, 32> record{};
  memcpy(record.data(), sfn, 11);
  record[11] = directory ? 16 : 32;
  record[26] = 2;
  record[28] = bytes;
  return record;
}
}  // namespace
int main() {
  assert(serialLogGate.beginLog());
  assert(serialLogGate.claimFrame() && !serialLogGate.claimFrame());
  assert(!serialLogGate.logsDrained() && !serialLogGate.beginLog());
  serialLogGate.endLog();
  assert(serialLogGate.logsDrained());
  serialLogGate.releaseFrame();
  assert(serialLogGate.beginLog());
  serialLogGate.endLog();
  assert(send("CM") == Event::None && logSerial.output.empty());
  assert(send("ND") == Event::None);
  logSerial.writable = 3;
  assert(send("S", false, true) == Event::Activity);
  assert(logSerial.output ==
         "STATUS:protocol=1,progress_sync=0,device=x4-pro,firmware=test-x4pro,free=80000,largest=40000\n");
  logSerial.output.clear();
  assert(send("CMNDS", false, false) == Event::None && logSerial.output == "ERR:not_on_home\n");
  logSerial.output.clear();
  assert(send("CMD: SCREENSHOT \r\n") == Event::Screenshot);
  assert(send("CMD:SCREENSHOT") == Event::None);
  serialTime += 1001;
  assert(send("") == Event::Screenshot);
  assert(send("CMNDA\x01") == Event::None);
  serialTime += 1001;
  assert(send("") == Event::None && logSerial.output == "ERR:cmd\n");
  logSerial.output.clear();
  Storage.records = {entry("AUTHORS    ", true, 0), entry("BOOK    TXT", false, 42), {}};
  const auto frame = list("/sdcard/Books");
  for (const auto c : frame) send(std::string(1, c));
  assert(logSerial.output == "DIR:/Books\n");
  assert(send("") == Event::Activity);
  assert(logSerial.output == "DIR:/Books\nd|AUTHORS\nf|BOOK.TXT|42|0\nEND\n");
  logSerial.output.clear();
  send(list("/Books"), false, true);
  assert(logSerial.output == "ERR:not_on_home\n");
  for (const char* path : {"/.crosspoint", "/System Volume Information", "/a/../b"}) {
    logSerial.output.clear();
    send(list(path));
    assert(logSerial.output == "ERR:protected_path\n");
  }
  SETTINGS.showHiddenFiles = true;
  logSerial.output.clear();
  send(list("/.crosspoint/WIFI.JSON.bak"));
  assert(logSerial.output == "ERR:protected_path\n");
  logSerial.output.clear();
  send(list("/sdcard/Bibliothèque/日本語"));
  assert(Storage.opened == "/Bibliothèque/日本語");
  send("");
  SETTINGS.showHiddenFiles = false;
  logSerial.output.clear();
  send(list("/missing"));
  assert(logSerial.output == "ERR:opendir\n");
  logSerial.output.clear();
  send(list("/book.epub"));
  assert(logSerial.output == "ERR:not_directory\n");
  logSerial.output.clear();
  send(list("/"));
  ++Storage.generation;
  send("");
  assert(logSerial.output == "DIR:/\nERR:list_failed\n");
  logSerial.output.clear();
  send(list("/"));
  send("", false, true);
  assert(logSerial.output == "DIR:/\nERR:not_on_home\n");
  auto mkdir = [](std::string path) {
    std::string frame = list(path);
    frame[4] = 'K';
    return frame;
  };
  logSerial.output.clear();
  send(mkdir("/sdcard/AUTHORS"), false, true);
  assert(!Storage.created && logSerial.output == "ERR:not_on_home\n");
  logSerial.output.clear();
  send(mkdir("/sdcard/AUTHORS"));
  send("");
  assert(Storage.created && logSerial.output == "OK\n");
  logSerial.output.clear();
  send(mkdir("/AUTHORS"));
  send("");
  assert(logSerial.output == "OK\n");
  logSerial.output.clear();
  send(mkdir("/zDev/Library deletions/test"));
  assert(logSerial.output == "ERR:protected_path\n");
  logSerial.output.clear();
  send(mkdir("/book.epub"));
  assert(logSerial.output == "ERR:not_directory\n");
  Storage.records.clear();
  logSerial.output.clear();
  send(mkdir("/AUTHORS"));
  send("");
  assert(logSerial.output == "ERR:mkdir_not_visible\n");
  logSerial.output.clear();
  send("CMNDW");
  send("CMNDS");
  assert(logSerial.output == "ERR:unknown_cmd\n");
  serialTime += 1001;
  logSerial.output.clear();
  send(std::string("CMNDA\0\1", 7));  // A 256-byte path exceeds the wire buffer.
  assert(logSerial.output == "ERR:path_too_long\n");
  serialTime += 1001;
  logSerial.output.clear();
  send(list(std::string("/safe\0extra", 11)));
  send("");
  assert(logSerial.output == "ERR:protected_path\n");
  serialTime += 1001;
  send("CMNDS");
  assert(logSerial.output.find("STATUS:protocol=1") != std::string::npos);
}
