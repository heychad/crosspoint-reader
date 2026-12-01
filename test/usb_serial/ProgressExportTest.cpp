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
void send(std::string bytes, bool home = true) {
  logSerial.input += bytes;
  do {
    usbserial::poll(home, false);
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

void testProgressExport() {
  const std::string book = "/Library/Book.epub";
  const std::string position = "/Library/cache/progress.bin";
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
  assert(reply(R"({"op":"apply","path":"/Library/Book.epub"})")["error"] == "unknown_operation");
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
