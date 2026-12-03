#include <Arduino.h>
#include <ArduinoJson.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <KOReaderDocumentId.h>
#include <Logging.h>
#include <ProgressFixtures.h>
#include <UsbSerialBrowser.h>
#include <zlib.h>

#include <cassert>
#include <string>

#include "activities/RenderLock.h"

RenderLock::RenderLock(Mode) {}
RenderLock::~RenderLock() = default;

namespace {
usbserial::Event lastEvent;

void send(std::string bytes, bool home = true) {
  logSerial.input += bytes;
  do {
    lastEvent = usbserial::poll(home, false, fixtureRenderer);
  } while (!logSerial.input.empty());
}
std::string littleEndian(uint32_t value, int count) {
  std::string bytes;
  for (int i = 0; i < count; ++i) bytes += static_cast<char>(value >> (8 * i));
  return bytes;
}
uint32_t checksum(const std::string& payload) {
  return crc32(0, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
}
std::string request(const std::string& json, bool corrupt = false) {
  logSerial.output.clear();
  for (char c : "CMNDP" + littleEndian(json.size(), 2)) send(std::string(1, c));
  assert(logSerial.output == "READY\n");
  assert(!serialLogGate.beginLog());
  std::string expected = logSerial.output;
  for (size_t i = 0; i < json.size(); i += 256) {
    send(json.substr(i, 256));
    expected += '\x06';
    assert(logSerial.output == expected);
  }
  logSerial.output.clear();
  for (char c : littleEndian(checksum(json) ^ uint32_t(corrupt), 4)) send(std::string(1, c));
  assert(serialLogGate.beginLog());
  serialLogGate.endLog();
  return logSerial.output;
}
JsonDocument reply(const std::string& requestBody) {
  const auto frame = request(requestBody);
  const auto end = frame.find('\n');
  assert(frame.starts_with("SYNC:") && end != frame.npos);
  const auto length = std::stoul(frame.substr(5, end - 5));
  const auto body = frame.substr(end + 1, length);
  assert(frame.substr(end + 1 + length) == littleEndian(checksum(body), 4));
  JsonDocument result;
  assert(!deserializeJson(result, body));
  return result;
}
}  // namespace

namespace {
// Give the production enumerator complete FAT long-name records, including matching short-entry checksums.
void addEntry(const std::string& directory, const std::string& name, bool folder) {
  auto& entries = Storage.directories[directory];
  std::array<uint8_t, 32> shortEntry{};
  memcpy(shortEntry.data(), "TESTNA~1   ", 11);
  shortEntry[11] = folder ? 0x10 : 0x20;
  shortEntry[26] = 2;
  uint8_t sum = 0;
  for (int i = 0; i < 11; ++i) sum = uint8_t((sum >> 1) | (sum << 7)) + shortEntry[i];
  const size_t chunks = (name.size() + 12) / 13;
  for (size_t n = chunks; n; --n) {
    std::array<uint8_t, 32> lfn{};
    lfn[0] = uint8_t(n | (n == chunks ? 0x40 : 0));
    lfn[11] = 0x0f;
    lfn[13] = sum;
    size_t idx = (n - 1) * 13;
    for (int offset : {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30}) {
      uint16_t c = idx < name.size() ? uint8_t(name[idx]) : idx == name.size() ? 0 : 0xffff;
      lfn[offset] = uint8_t(c);
      lfn[offset + 1] = uint8_t(c >> 8);
      ++idx;
    }
    entries.push_back(lfn);
  }
  entries.push_back(shortEntry);
}

JsonDocument books(unsigned cursor, bool extras = false) {
  const std::string operation = extras ? "extras_books" : "books";
  return reply("{\"op\":\"" + operation + "\",\"cursor\":" + std::to_string(cursor) + "}");
}

JsonDocument compareRequest(const JsonDocument& exported, bool recovery = false) {
  JsonDocument cmd;
  cmd["op"] = "compare";
  cmd["path"] = "/Library/Book.epub";
  for (const auto key : {"revision", "device_id", "document", "progress", "percentage"}) cmd[key] = exported[key];
  cmd["local_percentage"] = exported["percentage"];
  if (recovery) {
    cmd["allow_recovery"] = true;
    cmd["has_saved"] = exported["has_saved"];
  }
  return cmd;
}

JsonDocument runCompare(const JsonDocument& command) {
  std::string json;
  serializeJson(command, json);
  return reply(json);
}

void testApply(const JsonDocument& exported, const std::string& position) {
  const auto original = Storage;
  const auto old = Storage.files.at(position);
  const auto previous = position + ".prev";
  const std::string exportQuery = R"({"op":"export","path":"/Library/Book.epub"})";
  auto cmd = compareRequest(exported);
  cmd["op"] = "apply";
  cmd["percentage"] = 0.5;
  cmd["progress"] = "/body/p/text().40";
  ProgressMapper::mappedPage = 4;
  ProgressMapper::mappedOffset = 40;

  ProgressMapper::changeCard = true;
  assert(runCompare(cmd)["error"] == "reader_changed" && Storage.files == original.files);
  ProgressMapper::changeCard = false;
  ProgressMapper::mappedPage = 65535;
  assert(runCompare(cmd)["error"] == "position_mapping_failed" && Storage.files == original.files);
  ProgressMapper::mappedPage = 4;

  Storage.files["/.crosspoint/USBRPL.ACT"] = "";
  assert(runCompare(cmd)["error"] == "recovery_pending");
  assert(Storage.files.at(position) == old && !Storage.files.count(previous));
  Storage.files.erase("/.crosspoint/USBRPL.ACT");

  Storage.failRenameSource = position + ".tmp";
  assert(runCompare(cmd)["error"] == "save_failed");
  assert(!Storage.files.count(position) && Storage.files.at(previous) == old);
  assert(reply(exportQuery)["revision"] == exported["revision"]);

  Storage.failRenameSource.clear();
  const auto applied = runCompare(cmd);
  assert(applied["applied"] == true && applied["settled"] == false);
  assert(lastEvent == usbserial::Event::ProgressApplied);
  assert(Storage.files.at(previous) == old);
  assert(Storage.files.at(position) == std::string("\x01\x00\x04\x00\x08\x00\x28\x00\x00\x00", 10));
  assert(runCompare(cmd)["error"] == "reader_changed");
  const auto newest = reply(exportQuery);
  assert(newest["percentage"] == 0.5 && newest["progress"] == "/body/p/text().40");
  auto settle = compareRequest(newest);
  settle["op"] = "settle";
  const auto files = Storage.files;
  assert(runCompare(settle)["settled"] == false && Storage.files == files);

  Storage = original;
  ProgressMapper::mappedPage = 2;
  ProgressMapper::mappedOffset = 25;
}

void testColdRecovery(const std::string& position) {
  const auto original = Storage;
  Storage.files.erase(position);
  Epub::requireIndex = true;
  const auto cache = position.substr(0, position.rfind('/'));
  const auto index = cache + "/book.bin";
  const auto stage = cache + "/spine.bin.tmp";
  const auto files = Storage.files;
  const std::string exportQuery = R"({"op":"export","path":"/Library/Book.epub","allow_recovery":true})";
  const auto exported = reply(exportQuery);
  assert(exported["has_saved"] == false && exported["local_unavailable"] == true && Storage.files == files);
  auto cmd = compareRequest(exported, true);
  cmd["percentage"] = 0.4;
  cmd["progress"] = "/body/p/text().40";
  cmd["revision"] = 12;
  assert(runCompare(cmd)["error"] == "reader_changed" && Storage.files == files);
  cmd["revision"] = exported["revision"];

  cmd["progress"] = "";
  assert(runCompare(cmd)["error"] == "book_load_failed" && Storage.files == files);
  cmd["progress"] = "/body/p/text().40";

  Epub::changeCardAtLoad = true;
  assert(runCompare(cmd)["error"] == "reader_changed" && Storage.files == files);
  Epub::changeCardAtLoad = false;
  Storage.files[stage] = "existing";
  assert(runCompare(cmd)["error"] == "book_load_failed");
  assert(Storage.files.at(stage) == "existing" && !Storage.files.contains(index));
  Storage.files.erase(stage);
  Storage.files["/.crosspoint/USBRPL.ACT"] = "";
  assert(runCompare(cmd)["error"] == "recovery_pending" && !Storage.files.contains(index));
  Storage.files.erase("/.crosspoint/USBRPL.ACT");

  assert(runCompare(cmd)["choice"] == "ask");
  assert(Storage.files.contains(index) && !Storage.files.contains(position));
  Storage.files.erase(index);
  cmd["op"] = "apply";
  const auto applied = runCompare(cmd);
  assert(applied["applied"] == true && Storage.files.contains(index) && Storage.files.contains(position));
  assert(lastEvent == usbserial::Event::ProgressApplied);
  assert(runCompare(cmd)["error"] == "reader_changed");

  Storage = original;
  Epub::requireIndex = false;
}

void testComparison(const JsonDocument& exported) {
  auto cmd = compareRequest(exported);
  const auto files = Storage.files;
  assert(runCompare(cmd)["choice"] == "match");
  cmd["percentage"] = 0.2505;
  cmd["same_locator"] = true;
  const auto runs = ProgressMapper::comparisons;
  assert(runCompare(cmd)["choice"] == "match" && ProgressMapper::comparisons == runs);
  cmd["percentage"] = 0.252;
  assert(runCompare(cmd)["choice"] == "server");
  cmd["percentage"] = 0.1;
  assert(runCompare(cmd)["choice"] == "reader");
  KOREADER_STORE.behavior = KOReaderSyncBehavior::ASK;
  assert(runCompare(cmd)["choice"] == "ask");
  KOREADER_STORE.behavior = KOReaderSyncBehavior::SMART;
  cmd["local_percentage"] = nullptr;
  assert(runCompare(cmd)["choice"] == "ask");
  cmd["local_percentage"] = 2;
  assert(runCompare(cmd)["error"] == "invalid_saved_progress");
  cmd["local_percentage"] = 0.25;
  cmd["percentage"] = "0.1";
  assert(runCompare(cmd)["error"] == "invalid_remote_progress");
  cmd["percentage"] = 0.1;
  cmd["progress"] = std::string("/x\0x", 4);
  assert(runCompare(cmd)["error"] == "invalid_remote_progress");
  cmd["progress"] = std::string(4097, 'x');
  assert(runCompare(cmd)["error"] == "invalid_remote_progress");
  cmd["progress"] = exported["progress"];
  for (auto key : {"device_id", "document", "revision"}) {
    cmd[key] = "stale";
    assert(runCompare(cmd)["error"] == "reader_changed");
    cmd[key] = exported[key];
  }
  ++Storage.generation;
  ProgressMapper::changeCard = true;
  assert(runCompare(cmd)["error"] == "reader_changed");
  ProgressMapper::changeCard = false;
  assert(files == Storage.files);
}

void testBookDiscovery() {
  Storage = {};
  addEntry("/", "Authors", true);
  addEntry("/", ".crosspoint", true);
  addEntry("/", "After.epub", false);
  addEntry("/Authors", "Shelf", true);
  addEntry("/Authors", "Unread.epub", false);
  addEntry("/Authors", "Notes.pdf", false);
  addEntry("/Authors", "Images.xtc", false);
  addEntry("/.crosspoint", "Hidden.epub", false);
  std::vector<std::string> wanted;
  for (int i = 0; i < 7; ++i) {
    const std::string name = "Novel " + std::to_string(i) + ".epub";
    const std::string path = "/Authors/Shelf/" + name;
    addEntry("/Authors/Shelf", name, false);
    wanted.push_back(path);
  }
  wanted.push_back("/After.epub");
  for (const auto& path : wanted) {
    const auto cache = Epub::cachePathForFilePath(path, "/.crosspoint");
    addEntry("/.crosspoint", cache.substr(cache.rfind('/') + 1), true);
    Storage.files[cache + "/progress.bin"] = std::string("\x01\x00\x01\x00\x08\x00", 6);
  }
  const auto collect = [&](bool extras) {
    std::vector<std::string> results;
    for (unsigned i = 0; i < 32; ++i) {
      const auto page = books(i, extras);
      assert(page["error"].isNull() && page["next"] == i + 1 && page["books"].size() <= 4);
      for (auto p : page["books"].as<JsonArrayConst>()) results.push_back(p.as<std::string>());
      if (page["done"] == true) return results;
    }
    std::abort();
  };
  // A cache and a legacy page number alone do not establish usable pagination.
  const auto unreadCache = Epub::cachePathForFilePath("/Authors/Unread.epub", "/.crosspoint");
  addEntry("/.crosspoint", unreadCache.substr(unreadCache.rfind('/') + 1), true);
  Storage.files[unreadCache + "/progress.bin"] = std::string("\x00\x00\x01\x00", 4);
  const auto before = Storage.files;
  assert(collect(false) == wanted);
  auto extras = wanted;
  extras.insert(extras.end() - 1, {"/Authors/Unread.epub", "/Authors/Images.xtc"});
  assert(collect(true) == extras && Storage.files == before);
  assert(books(1)["error"] == "invalid_cursor");
  assert(books(0)["done"] == false);
  assert(books(1, true)["error"] == "invalid_cursor");
  assert(books(9)["error"] == "invalid_cursor");
  assert(books(1)["error"].isNull());
  ++Storage.generation;
  assert(books(2)["error"] == "book_scan_failed");
  assert(books(3)["error"] == "invalid_cursor");
  assert(books(0)["done"] == false);
  serialTime += 30000;
  assert(books(1)["error"] == "invalid_cursor");
  assert(books(0)["done"] == false);
  send("", false);
  assert(books(1)["error"] == "invalid_cursor");
  assert(books(0)["done"] == false);
  usbserial::cancelBeforeRawDrive();
  assert(books(1)["error"] == "invalid_cursor");
  Storage.files[unreadCache + "/progress.bin"] = std::string(20, '!');
  bool sawError = false;
  for (unsigned i = 0; i < 32; ++i) {
    const auto page = books(i);
    if (page["error"] == "book_scan_failed") {
      assert(page["books"].isNull());
      sawError = true;
      break;
    }
    assert(!page["done"].as<bool>());
  }
  assert(sawError);
  assert(collect(true) == extras);

  Storage = {};
}
}  // namespace

void testProgressExport() {
  testBookDiscovery();
  const std::string book = "/Library/Book.epub";
  const auto position = Epub::cachePathForFilePath(book, "/.crosspoint") + "/progress.bin";
  const std::string query = R"({"op":"export","path":"/Library/Book.epub"})";
  Storage.files[book] = "epub";
  Storage.files[position] = std::string("\x01\x00\x02\x00\x08\x00\x19\x00\x00\x00", 10);
  // Distinguish every sample with nonrepeating content. The final one is shorter than a full chunk.
  std::string data(16421, ' ');
  uint32_t seed = 1;
  for (char& c : data) {
    seed = 1664525U * seed + 1013904223U;
    c = static_cast<char>(seed >> 24);
  }
  Storage.files[book] = data;
  const auto samples = data.substr(0, 1024) + data.substr(1024, 1024) + data.substr(4096, 1024) + data.substr(16384);
  assert(KOReaderDocumentId::calculate(book) == std::to_string(checksum(samples)));
  Storage.failedSeek = 4096;
  assert(KOReaderDocumentId::calculate(book).empty());
  Storage.failedSeek = SIZE_MAX;
  Storage.shortRead = true;
  assert(KOReaderDocumentId::calculate(book).empty());
  Storage.shortRead = false;
  Storage.readFails = true;
  assert(KOReaderDocumentId::calculate(book).empty());
  Storage.readFails = false;
  Storage.closeFails = true;
  assert(KOReaderDocumentId::calculate(book).empty());
  Storage.closeFails = false;
  Storage.files[book] = "epub";
  const auto before = Storage.files;
  auto doc = reply(query + std::string(600, ' '));
  assert(doc["document"].as<std::string>() == std::to_string(checksum("epub")) &&
         doc["device_id"] == "crossink-000102030405");
  testComparison(doc);
  testApply(doc, position);
  testColdRecovery(position);
  const std::string normalized = before.at(position) + std::string("\xc5\x01\0\0\0\0", 6);
  assert(doc["revision"].as<uint32_t>() == checksum(normalized));
  assert(doc["percentage"] == 0.25 && doc["progress"] == "/body/p/text().25");
  assert(doc["position"]["page"] == 2 && doc["metadata"].isNull());
  ProgressMapper::changeCard = true;
  auto changed = reply(query);
  assert(changed["error"] == "reader_changed" && changed["progress"].isNull());
  ProgressMapper::changeCard = false;
  KOREADER_STORE.method = DocumentMatchMethod::FILENAME;
  KOREADER_STORE.metadata = true;
  doc = reply(query);
  assert(doc["document"].as<std::string>() == std::to_string(checksum("Book.epub")) &&
         doc["progress"] == "/original/body/p/text().25");
  assert(doc["metadata"]["filename"] == "Book.epub" && doc["position"].isNull());
  assert(reply(R"({"op":"apply","path":"/Library/Book.epub"})")["error"] == "reader_changed");
  assert(reply(R"({"op":"export","path":"/.crosspoint/book.epub"})")["error"] == "invalid_book");
  assert(reply(R"({"op":"export","path":"/Library/../x.epub"})")["error"] == "invalid_book");
  assert(reply(R"({"op":"export","path":"/Library/Book.epub\u0000.txt"})")["error"] == "invalid_book");
  assert(request("{") == "ERR:sync_json\n");
  assert(request(query, true) == "ERR:sync_crc\n");
  assert(Storage.files == before);
  usbserial::reset();
  Storage.files.erase(position);
  assert(reply(query)["error"] == "no_saved_progress");
  const std::string recovery = R"({"op":"export","allow_recovery":true,"path":"/Library/Book.epub"})";
  doc = reply(recovery);
  assert(doc["has_saved"] == false && doc["local_unavailable"] == true && doc["revision"] == 0);
  auto cmd = compareRequest(doc, true);
  cmd["percentage"] = 0.7;
  cmd["progress"] = "/original/body/p/text().5";
  assert(runCompare(cmd)["choice"] == "ask");
  cmd["has_saved"] = true;
  assert(runCompare(cmd)["error"] == "reader_changed");
  cmd["has_saved"] = false;
  cmd["progress"] = "/bad";
  assert(runCompare(cmd)["error"] == "position_mapping_failed");
  cmd["progress"] = "";
  assert(runCompare(cmd)["error"] == "position_mapping_failed");
  KOREADER_STORE.method = DocumentMatchMethod::BINARY;
  cmd = compareRequest(reply(recovery), true);
  cmd["percentage"] = 0.5;
  cmd["progress"] = "";
  cmd["position"]["pctQ"] = 500000;
  cmd["position"]["spine"] = 2;
  cmd["position"]["page"] = 1;
  cmd["position"]["pages"] = 3;
  assert(runCompare(cmd)["choice"] == "ask");
  cmd["position"]["pages"] = 1;
  assert(runCompare(cmd)["error"] == "position_mapping_failed");
  assert(!Storage.files.count(position));
  Storage.files[position] = std::string(20, '!');
  assert(reply(recovery)["error"] == "invalid_saved_progress");
  logSerial.output.clear();
  send("CMNDP" + littleEndian(30, 2));
  send("partial");
  serialTime += 5001;
  send("");
  assert(logSerial.output == "READY\nERR:timeout\n");
  usbserial::reset();
  logSerial.output.clear();
  send("CMNDP" + littleEndian(1, 2), false);
  assert(logSerial.output == "ERR:not_on_home\n");
  usbserial::reset();
  logSerial.output.clear();
  send("CMNDP" + littleEndian(12289, 2));
  assert(logSerial.output == "ERR:sync_size\n");
  usbserial::reset();
  logSerial.output.clear();
  send("CMNDP" + littleEndian(32, 2));
  send("partial");
  send("", false);
  assert(logSerial.output == "READY\nERR:not_on_home\n");
  assert(serialLogGate.beginLog());
  serialLogGate.endLog();
  usbserial::reset();
  logSerial.output.clear();
  HalMemory::failAllocation = true;
  send("CMNDP" + littleEndian(1, 2));
  HalMemory::failAllocation = false;
  assert(logSerial.output == "ERR:low_memory\n");
  usbserial::reset();
  Storage = {};
  KOREADER_STORE = {};
  logSerial.output.clear();
}
