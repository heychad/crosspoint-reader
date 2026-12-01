#include <Arduino.h>
#include <CrossPointSettings.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <ProgressFixtures.h>
#include <ProtectedPaths.h>
#include <SdCardFontSystem.h>
#include <UsbReplacement.h>
#include <UsbSerialBrowser.h>
#include <esp_rom_crc.h>
#include <util/BookCacheUtils.h>
#include <util/BookMove.h>
#include <util/BookMoveObserved.h>

#include <cassert>
namespace bookmove {
bool pending() { return pendingMove; }
unsigned moves = 0;
Result moveResult = Result::Moved;
bool managedBook(const std::string& path) { return path.ends_with(".epub") || path.ends_with(".txt"); }
Result moveIfUnchanged(const std::string& from, const std::string& to, const HalStorage::MutationSnapshot& seen) {
  ++moves;
  if (!Storage.mutationSnapshotUnchanged(seen)) return Result::Busy;
  if (moveResult != Result::Moved) return moveResult;
  return Storage.rename(from.c_str(), to.c_str()) ? Result::Moved : Result::Unavailable;
}
}  // namespace bookmove
using usbserial::Event;
namespace {
std::string list(std::string path) { return "CMNDA" + std::string{static_cast<char>(path.size()), '\0'} + path; }
Event send(std::string bytes, bool home = true, bool reader = false) {
  logSerial.input += bytes;
  return usbserial::poll(home, reader, fixtureRenderer);
}
std::array<uint8_t, 32> entry(const char* sfn, bool directory, unsigned bytes) {
  std::array<uint8_t, 32> record{};
  memcpy(record.data(), sfn, 11);
  record[11] = directory ? 16 : 32;
  record[26] = 2;
  record[28] = bytes;
  return record;
}
void testRenames() {
  const std::string from = "/Library/First.epub", to = "/Library/長い題名.epub";
  const auto field = [](const std::string& path) { return std::string{static_cast<char>(path.size()), '\0'} + path; };
  const auto rename = [&](const std::string& a, const std::string& b, bool home = true) {
    logSerial.output.clear();
    const auto frame = "CMNDN" + field(a) + field(b);
    auto event = Event::None;
    for (char c : frame) event = send(std::string(1, c), home);
    return event;
  };
  Storage.files[from] = "original";
  assert(rename("/sdcard" + from, to) == Event::BookMoved);
  assert(logSerial.output == "OK\n" && Storage.files.at(to) == "original" && !Storage.files.count(from));
  assert(rename(to, from) == Event::BookMoved);
  assert(bookmove::moves == 2);
  Storage.files[to] = "existing";
  rename(from, to);
  assert(logSerial.output == "ERR:target_exists\n" && Storage.files.at(to) == "existing");
  Storage.files.erase(to);
  rename(to, from);
  assert(logSerial.output == "ERR:not_found\n");
  rename(from, "/zDev/Library deletions/book.epub");
  assert(logSerial.output == "ERR:protected_path\n");
  rename("/CROSSP~1/first.epub", to);
  assert(logSerial.output == "ERR:protected_path\n");
  rename(from, "/Library/cover.png");
  assert(logSerial.output == "ERR:invalid_path\n");
  rename(from, to, false);
  assert(logSerial.output == "ERR:not_on_home\n");
  serialTime += 1001;
  logSerial.output.clear();
  send("CMNDN" + field(from));
  send("", false);
  send(field(to));
  assert(logSerial.output == "ERR:not_on_home\n");
  serialTime += 1001;
  logSerial.output.clear();
  send("CMNDN" + field(from));
  serialTime += 2001;
  send("");
  assert(logSerial.output == "ERR:cmd\n");
  bookmove::pendingMove = true;
  rename(from, to);
  assert(logSerial.output == "ERR:recovery_pending\n");
  bookmove::pendingMove = false;
  assert(bookmove::moves == 2);
  bookmove::moveResult = bookmove::Result::Conflict;
  assert(rename(from, to) == Event::None);
  assert(logSerial.output == "ERR:conflict\n" && Storage.files.at(from) == "original" && !Storage.files.count(to));
  bookmove::moveResult = bookmove::Result::Moved;
  Storage.files.erase(from);
  logSerial.output.clear();
}
void testDownloads() {
  const std::string path = "/zDev/timings-sample.json";
  const auto request = [](const std::string& path) {
    return "CMNDT" + std::string{static_cast<char>(path.size()), '\0'} + path;
  };
  const auto le32 = [](uint32_t value) {
    std::string result;
    for (int i = 0; i < 4; ++i) result.push_back(static_cast<char>(value >> (8 * i)));
    return result;
  };
  const auto roundTrip = [&](const std::string& bytes, uint32_t crc) {
    Storage.files[path] = bytes;
    logSerial.output.clear();
    for (char byte : request("/sdcard" + path)) send(std::string(1, byte));
    assert(!serialLogGate.beginLog());
    for (unsigned i = 0; i < 10000 && send("") == Event::Activity; ++i) {
    }
    assert(logSerial.output == "READY\n" + le32(bytes.size()) + bytes + le32(crc));
    assert(serialLogGate.beginLog());
    serialLogGate.endLog();
  };
  // CrossInk 2.0.0 handleCommand: T downloads, R removes. Never treat R as a read.
  Storage.files["/zDev/test.txt"] = "preserve";
  logSerial.output.clear();
  send(std::string("CMNDR\x0e\x00/zDev/test.txt", 21));
  send("");
  assert(logSerial.output == "ERR:unknown_cmd\n" && Storage.files.at("/zDev/test.txt") == "preserve");
  serialTime += 1001;
  logSerial.writable = 3;
  roundTrip("", 0);
  roundTrip("123456789", 0xcbf43926);
  std::string binary(8193, '\0');
  for (size_t i = 0; i < binary.size(); ++i) binary[i] = static_cast<char>(i);
  roundTrip(binary, esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(binary.data()), binary.size()));
  logSerial.writable = 1000;
  Storage.files[path].clear();
  logSerial.output.clear();
  send(request(path));
  Storage.closeFails = true;
  send("");
  Storage.closeFails = false;
  assert(logSerial.output == "READY\n" + le32(0));
  assert(!serialLogGate.beginLog());
  send("CMNDS");
  Storage.files[path] = binary;
  SETTINGS.showHiddenFiles = true;
  for (const char* denied : {"/", "/.crosspoint/WIFI.JSON", "/CROSSP~1/opds.json", "/CRO~AB12/wifi.json",
                             "/a/b/DAT~BEEF/file", "/a/../b", "/XTCache/file"}) {
    logSerial.output.clear();
    send(request(denied));
    assert(logSerial.output == "ERR:protected_path\n");
  }
  SETTINGS.showHiddenFiles = false;
  logSerial.output.clear();
  send(request(path), false, true);
  assert(logSerial.output == "ERR:not_on_home\n");
  logSerial.output.clear();
  send(request("/missing"));
  assert(logSerial.output == "ERR:fopen\n");
  logSerial.output.clear();
  send(request("/Books"));
  assert(logSerial.output == "ERR:is_directory\n");
  for (int failure = 0; failure < 6; ++failure) {
    logSerial.output.clear();
    logSerial.writable = 3;
    send(request(path));
    send("");
    const auto partial = logSerial.output;
    assert(partial.starts_with("READY\n") && partial.size() < binary.size());
    switch (failure) {
      case 0:
        ++Storage.generation;
        break;
      case 1:
        logSerial.attached = false;
        break;
      case 2:
        break;  // Leave Home.
      case 3:
        usbserial::cancelBeforeRawDrive();
        break;
      case 4:
        logSerial.writable = 0;
        serialTime += 5001;
        break;
      case 5:
        Storage.readFails = true;
        break;
    }
    for (int i = 0; i < 75; ++i) send("", failure != 2);
    if (failure != 5)
      assert(logSerial.output == partial);
    else
      assert(logSerial.output.size() <= 10 + 1024);
    if (failure != 1 && failure != 3) assert(!serialLogGate.beginLog());
    logSerial.attached = true;
    logSerial.writable = 1000;
    Storage.readFails = false;
    logSerial.output.clear();
    send("CMNDS");
    assert(logSerial.output.starts_with("STATUS:protocol=1"));
  }
  logSerial.output.clear();
  Storage.files.erase(path);
}
void testUploads() {
  const auto writeHeader = [](const std::string& path, uint32_t length) {
    std::string frame = list(path);
    frame[4] = 'W';
    for (int i = 0; i < 4; ++i) frame += static_cast<char>(length >> (8 * i));
    return frame;
  };
  const std::string target = "/Library/Book.epub";
  const auto header = writeHeader(target, 9);
  for (char byte : header) send(std::string(1, byte));
  assert(logSerial.output == "READY\n");
  send("123456789");
  send("");
  assert(logSerial.output.back() == '\x06');
  // Published CRC-32 check vector for "123456789", little endian.
  assert(!Storage.files.count(target));
  send(std::string("\x26\x39\xf4\xcb", 4));
  send("");
  assert(Storage.files.at(target) == "123456789" && logSerial.output.ends_with("OK\n") && library::dirtyMarks == 1);
  logSerial.output.clear();
  send(header);
  assert(logSerial.output == "READY\n" && Storage.files.at(target) == "123456789");
  send("bad input");
  send("");
  send(std::string(4, '\0'));
  assert(logSerial.output.ends_with("ERR:crc\n") && Storage.files.at(target) == "123456789");
  serialTime += 1001;
  const std::string other = "/Library/Other.epub";
  const std::string stage = protectedpaths::USB_UPLOAD_STAGE;
  Storage.files[protectedpaths::LEGACY_USB_UPLOAD_STAGE] = "old firmware staging";
  logSerial.output.clear();
  send(writeHeader(other, 257));
  send(std::string(256, 'a'));
  assert(logSerial.output == "READY\n\x06" && Storage.files.at(stage).size() == 256);
  logSerial.attached = false;
  send("");
  logSerial.attached = true;
  assert(!Storage.files.count(other) && !Storage.files.count(stage));
  logSerial.output.clear();
  send(writeHeader(other, 257));
  assert(logSerial.output == "READY\n");
  ++Storage.generation;
  Storage.files[stage] = "another transfer";
  logSerial.attached = false;
  send("");
  logSerial.attached = true;
  assert(Storage.files.at(stage) == "another transfer" && !Storage.files.count(other));
  logSerial.output.clear();
  send(writeHeader(other, 1));
  Storage.syncFails = true;
  send("a");
  Storage.syncFails = false;
  assert(logSerial.output == "READY\nERR:write\n" && !Storage.files.count(other));
  serialTime += 1001;
  logSerial.output.clear();
  send(writeHeader(other, 9));
  Storage.corruptRead = true;
  send("123456789");
  send("");
  Storage.corruptRead = false;
  send(std::string("\x26\x39\xf4\xcb", 4));
  send("");
  assert(logSerial.output.ends_with("ERR:crc\n") && !Storage.files.count(other));
  serialTime += 1001;
  logSerial.output.clear();
  send(writeHeader(other, 0));
  Storage.files[other] = "other writer";
  send(std::string(4, '\0'));
  send("");
  assert(logSerial.output.ends_with("ERR:write\n") && Storage.files.at(other) == "other writer");
  serialTime += 1001;
  logSerial.output.clear();
  const auto crcBytes = [](const std::string& bytes) {
    uint32_t crc = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
    std::string result;
    for (int i = 0; i < 4; ++i) result += static_cast<char>(crc >> (8 * i));
    return result;
  };
  const auto uploadNew = [&](const std::string& path, const std::string& bytes) {
    logSerial.output.clear();
    send(writeHeader(path, bytes.size()));
    assert(logSerial.output == "READY\n");
    if (!bytes.empty()) {
      send(bytes);
      send("");
      assert(logSerial.output == "READY\n\x06");
    }
    send(crcBytes(bytes));
    assert(logSerial.output.ends_with("OK\n") && Storage.files.at(path) == bytes);
  };
  const unsigned beforeBooks = library::dirtyMarks;
  for (const auto* path : {"/Library/notes.md", "/Library/Guide.txt", "/Library/reader.xtc", "/Library/reader.xtch"})
    uploadNew(path, "book");
  assert(library::dirtyMarks == beforeBooks + 4);
  const unsigned beforeFonts = sdFontSystem.dirtyMarks;
  uploadNew("/FoNtS/Family/Test.ttf", std::string("sfnt\0", 5));
  uploadNew("/Library/Illustrations/new.png", std::string("a\0b", 3));
  uploadNew("/zDev/empty", "");
  assert(library::dirtyMarks == beforeBooks + 4 && sdFontSystem.dirtyMarks == beforeFonts + 1);
  logSerial.output.clear();
  send(writeHeader("/Library/Guide.txt", 9));
  assert(logSerial.output == "ERR:target_exists\n" && Storage.files.at("/Library/Guide.txt") == "book");
  serialTime += 1001;
  for (const auto* denied :
       {"/.crosspoint/private", "/Library/new/ABC~ABCD/payload", "/zDev/Library deletions/new.bin"}) {
    logSerial.output.clear();
    send(writeHeader(denied, 1));
    while (logSerial.available()) send("");
    assert(logSerial.output == "ERR:protected_path\n" && !Storage.files.count(denied));
    serialTime += 1001;
  }
  logSerial.output.clear();
  send(writeHeader("/FoNtS/bad.otf", 9));
  send("123456789");
  send("");
  send(std::string(4, '\0'));
  assert(logSerial.output.ends_with("ERR:crc\n") && !Storage.files.count("/FoNtS/bad.otf"));
  assert(sdFontSystem.dirtyMarks == beforeFonts + 1);
  serialTime += 1001;
  assert(Storage.files.at(protectedpaths::LEGACY_USB_UPLOAD_STAGE) == "old firmware staging");
  const auto replace = [&](const std::string& content) {
    serialTime += 1001;
    logSerial.output.clear();
    send(writeHeader(target, content.size()));
    assert(logSerial.output == "READY\n");
    send(content);
    send("");
    send(crcBytes(content));
  };
  const std::string backup = "/.crosspoint/USBRPL.OLD";
  const std::string intent = "/.crosspoint/USBRPL.ACT";
  replace("new edition");
  assert(logSerial.output.ends_with("OK\n") && Storage.files.at(target) == "new edition");
  assert(lastCleared == target && !Storage.files.count(backup) && !Storage.files.count(intent));
  Storage.failRenameSource = stage;
  Storage.blockRecoveryRename = true;
  replace("next edition");
  assert(logSerial.output.ends_with("ERR:write\n") && !Storage.files.count(target) &&
         Storage.files.at(backup) == "new edition");
  Storage.failRenameSource.clear();
  Storage.blockRecoveryRename = false;
  // An unfinished replacement from before the stage filename changed uses the URP1 record.
  assert(Storage.remove(protectedpaths::LEGACY_USB_UPLOAD_STAGE));
  assert(Storage.rename(stage.c_str(), protectedpaths::LEGACY_USB_UPLOAD_STAGE));
  auto& legacyRecord = Storage.files.at("/.crosspoint/USBRPL.JRN");
  assert(legacyRecord.substr(0, 4) == "URP2");
  legacyRecord.replace(0, 4, "URP1");
  legacyRecord.replace(legacyRecord.size() - 4, 4, crcBytes(legacyRecord.substr(0, legacyRecord.size() - 4)));
  assert(usbserial::replacement::recover() && Storage.files.at(target) == "new edition" &&
         !Storage.files.count(intent));
  Storage.failRemovePath = backup;
  replace("published, cleanup pending");
  assert(logSerial.output.ends_with("ERR:write\n") && Storage.files.at(target) == "published, cleanup pending");
  assert(Storage.files.at(backup) == "new edition" && Storage.files.count(intent));
  Storage.failRemovePath.clear();
  // Even if the name still exists, an interrupted remove may already have freed its clusters.
  assert(!usbserial::replacement::recover() && Storage.files.count(backup));
  // Simulate a remount where the old name was durably removed but the markers survived.
  assert(Storage.remove(backup.c_str()));
  const std::string journal = "/.crosspoint/USBRPL.JRN";
  auto record = Storage.files.at(journal);
  Storage.files[journal][5] ^= 1;
  assert(!usbserial::replacement::recover() && Storage.files.count(intent));
  Storage.files[journal] = record;
  Storage.files[target][0] ^= 1;
  assert(!usbserial::replacement::recover() && Storage.files.count(intent));
  Storage.files[target][0] ^= 1;
  assert(usbserial::replacement::recover() && !Storage.files.count(backup) && !Storage.files.count(intent));
  assert(usbserial::replacement::recover());
  serialTime += 1001;
  logSerial.output.clear();
  const std::string longPath = "/Library/Illustrated.EPUB";
  std::string body(32769, 'a');
  for (size_t i = 0; i < body.size(); ++i) body[i] = static_cast<char>(i % 251);
  send(writeHeader(longPath, body.size()));
  for (size_t i = 0; i < body.size(); i += 256) {
    logSerial.output.clear();
    send(body.substr(i, 256));
    assert(logSerial.output == (i + 256 < body.size() ? "\x06" : ""));
  }
  serialTime += 1001;
  send("");
  assert(logSerial.output == "BUSY:write:16384\n");
  send("");
  send("");
  assert(logSerial.output.ends_with("\x06"));
  send(crcBytes(body));
  assert(logSerial.output.ends_with("OK\n") && Storage.files.at(longPath) == body && !Storage.files.count(stage));

  for (unsigned cause = 0; cause < 4; ++cause) {
    const std::string interrupted = "/Library/Interrupted.epub";
    logSerial.output.clear();
    send(writeHeader(interrupted, 512));
    send(std::string(256, 'x'));
    assert(logSerial.output == "READY\n\x06");
    if (cause == 0) {
      serialTime += 45001;
      send("");
      assert(logSerial.output.ends_with("ERR:timeout\n"));
    } else if (cause == 1) {
      send("", false, true);
      assert(logSerial.output.ends_with("ERR:not_on_home\n"));
    } else if (cause == 2) {
      usbserial::cancelBeforeRawDrive();
      usbserial::reset();
    } else {
      logSerial.attached = false;
      send("");
      logSerial.attached = true;
    }
    assert(!Storage.files.count(interrupted) && !Storage.files.count(stage));
    serialTime += 1001;
  }

  logSerial.output.clear();
  send(writeHeader("/Library/Another.epub", 0), false, true);
  assert(logSerial.output == "ERR:not_on_home\n");
  serialTime += 1001;
  logSerial.output.clear();
  bookmove::pendingMove = true;
  send(writeHeader("/Library/Another.epub", 0));
  assert(logSerial.output == "ERR:book_move_pending\n" && !Storage.files.count(stage));
  bookmove::pendingMove = false;
  serialTime += 1001;
  logSerial.output.clear();
  const std::string emptyPath = "/Library/Empty.epub";
  send(writeHeader(emptyPath, 0));
  send(std::string(4, '\0'));
  assert(logSerial.output == "READY\nOK\n" && Storage.files.count(emptyPath) && Storage.files.at(emptyPath).empty());
  logSerial.output.clear();
  const std::string failedPath = "/Library/Failed.epub";
  send(writeHeader(failedPath, 9));
  send("123456789");
  send("");
  ++Storage.generation;
  send(crcBytes("123456789"));
  assert(logSerial.output.ends_with("ERR:write\n") && !Storage.files.count(failedPath));
  serialTime += 1001;
  logSerial.output.clear();
  send(writeHeader(failedPath, 9));
  send("123456789");
  send("");
  Storage.renameFails = true;
  send(crcBytes("123456789"));
  Storage.renameFails = false;
  assert(logSerial.output.ends_with("ERR:write\n") && !Storage.files.count(failedPath) && Storage.files.count(stage));
  assert(usbserial::replacement::recover() && Storage.files.at(failedPath) == "123456789" &&
         !Storage.files.count(stage));
  serialTime += 1001;
  logSerial.output.clear();
  SETTINGS.showHiddenFiles = true;
  send(list("/.crosspoint/USB-UPLOAD.TMP"));
  assert(logSerial.output == "ERR:protected_path\n");
  SETTINGS.showHiddenFiles = false;
  logSerial.output.clear();
}
}  // namespace

void testProgressExport();
int main() {
  testProgressExport();
  testUploads();
  testRenames();
  testDownloads();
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
  send("CMNDQ");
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
