#include "UsbProgressExport.h"

#include <ArduinoJson.h>
#include <BoundedJsonAllocator.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Memory.h>
#include <ProgressMapper.h>
#include <PsramJsonHeap.h>
#include <RemotePositionMapping.h>
#include <SplitChapterPositions.h>
#include <StoredPathSpelling.h>
#include <Utf8.h>
#include <esp_mac.h>
#include <esp_rom_crc.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "UsbProgressBooks.h"
#include "UsbReplacement.h"
#include "UsbSerialPath.h"
#include "activities/RenderLock.h"
#include "activities/reader/EpubReaderUtils.h"
#include "activities/reader/EpubSavedPosition.h"
#include "util/BookMove.h"

namespace usbserial {
namespace {
enum class PositionOp { Export, Compare, Apply, Settle };

// Inky fingerprints the logical CrossInk record with sequence zero, independent of its slot.
uint32_t revision(const progress_record::Fields& saved) {
  const auto offset = saved.hasVisibleTextOffset ? saved.visibleTextOffset : 0;
  const uint8_t bytes[16] = {uint8_t(saved.spineIndex),
                             uint8_t(saved.spineIndex >> 8),
                             uint8_t(saved.pageNumber),
                             uint8_t(saved.pageNumber >> 8),
                             uint8_t(saved.pageCount),
                             uint8_t(saved.pageCount >> 8),
                             uint8_t(offset),
                             uint8_t(offset >> 8),
                             uint8_t(offset >> 16),
                             uint8_t(offset >> 24),
                             progress_record::RECORD_MARKER,
                             uint8_t(saved.hasVisibleTextOffset)};
  return progress_record::crc32(bytes, sizeof(bytes));
}

bool matchesText(JsonVariantConst field, std::string_view expected) {
  const auto text = field.as<JsonString>();
  return text && std::string_view(text.c_str(), text.size()) == expected;
}

bool percentageField(JsonVariantConst value) {
  const float number = value.as<float>();
  return value.is<float>() && std::isfinite(number) && number >= 0 && number <= 1;
}

std::optional<KOReaderRichPosition> richPosition(JsonObjectConst fields) {
  if (!KOREADER_STORE.supportsRichProgress() || !fields["pctQ"].is<uint32_t>() ||
      fields["pctQ"].as<uint32_t>() > 1000000 || !fields["spine"].is<uint16_t>() || !fields["page"].is<uint16_t>() ||
      !fields["pages"].is<uint16_t>() || fields["page"].as<uint16_t>() >= fields["pages"].as<uint16_t>())
    return {};
  KOReaderRichPosition rich;
  rich.pctQ = fields["pctQ"];
  rich.spineIndex = fields["spine"];
  rich.pageNumber = fields["page"];
  rich.totalPages = fields["pages"];
  if (fields["para"].is<uint16_t>()) rich.paragraphIndex = fields["para"].as<uint16_t>();
  const auto xpath = fields["xpath"].as<JsonString>();
  if (xpath && xpath.size() <= 120 && !memchr(xpath.c_str(), 0, xpath.size()))
    rich.xpath.assign(xpath.c_str(), xpath.size());
  return rich;
}

const char* saveMappedPosition(const Epub& book, const CrossPointPosition& mapped,
                               const HalStorage::MutationSnapshot& snapshot) {
  // The native record uses 16-bit page and spine fields. Check the page before adding one.
  if (mapped.pageNumber < 0 || mapped.pageNumber >= UINT16_MAX || mapped.spineIndex > UINT16_MAX ||
      mapped.totalPages > UINT16_MAX)
    return "position_mapping_failed";
  struct Write {
    const Epub& book;
    const CrossPointPosition& position;
    const HalStorage::MutationSnapshot& snapshot;
    const char* error = "reader_changed";
  } write{book, mapped, snapshot};
  Storage.withStorageLock(
      [](void* context) {
        auto& w = *static_cast<Write*>(context);
        if (!Storage.mutationSnapshotUnchanged(w.snapshot) || !Storage.observedSdmmcHealthy()) return false;
        if (bookmove::pending() || !replacement::journalClear()) {
          w.error = "recovery_pending";
          return false;
        }
        const std::optional<uint32_t> offset =
            w.position.hasVisibleTextOffset ? std::optional(w.position.visibleTextOffset) : std::nullopt;
        const int pages = std::max(w.position.totalPages, w.position.pageNumber + 1);
        if (!EpubReaderUtils::saveProgress(w.book, w.position.spineIndex, w.position.pageNumber, pages, offset)) {
          w.error = "save_failed";
          return false;
        }
        w.error = nullptr;
        return true;
      },
      &write);
  return write.error;
}

const char* prepareMappingBook(Epub& book, bool canBuild, HalStorage::MutationSnapshot& snapshot) {
  if (book.load(false, true)) return nullptr;
  if (!canBuild) return "book_load_failed";

  struct Build {
    Epub& book;
    HalStorage::MutationSnapshot& snapshot;
    const char* error = "reader_changed";
  } build{book, snapshot};
  Storage.withStorageLock(
      [](void* context) {
        auto& b = *static_cast<Build*>(context);
        if (!Storage.mutationSnapshotUnchanged(b.snapshot)) return false;
        if (bookmove::pending() || !replacement::journalClear()) {
          b.error = "recovery_pending";
          return false;
        }
        if (!b.book.buildMissingMetadata()) {
          b.error = "book_load_failed";
          return false;
        }
        // Only this cache builder could mutate the card while the lock was held.
        if (!Storage.beginMutationSnapshot(b.snapshot)) return false;
        b.error = nullptr;
        return true;
      },
      &build);
  return build.error;
}

const char* mapBookRequest(JsonObjectConst request, JsonDocument& response, const std::string& path,
                           const progress_record::Fields& saved, bool recovery, bool filename, GfxRenderer& renderer,
                           PositionOp op, HalStorage::MutationSnapshot& snapshot, bool& applied) {
  const bool comparing = op == PositionOp::Compare;
  const auto local = request["local_percentage"];
  if (comparing && !local.isNull() && !percentageField(local)) return "invalid_saved_progress";
  const auto xpath = request["progress"].as<JsonString>();
  if ((!request["progress"].isNull() && !xpath) ||
      (xpath && (xpath.size() > 4096 || memchr(xpath.c_str(), 0, xpath.size()))) ||
      !percentageField(request["percentage"]))
    return "invalid_remote_progress";
  const float remotePct = request["percentage"].as<float>();
  const bool match = comparing && !local.isNull() && std::fabs(local.as<float>() - remotePct) <= 0.001f;
  const bool paged = saved.hasPageCount && saved.pageNumber < saved.pageCount;
  if (paged && match && (request["same_locator"] | false)) {
    response["choice"] = "match";
    return nullptr;
  }
  KOReaderProgress remote{};
  if (xpath) remote.progress.assign(xpath.c_str(), xpath.size());
  remote.percentage = remotePct;
  remote.position = richPosition(request["position"].as<JsonObjectConst>());
  std::shared_ptr<Epub> book = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
  if (!book) return "low_memory";
  if (const auto* error =
          prepareMappingBook(*book, recovery && (!remote.progress.empty() || remote.position), snapshot))
    return error;
  if (book->getBookSize() == 0 || book->getSpineItemsCount() <= 0) return "position_mapping_failed";
  const bool recovering = !paged || saved.spineIndex >= book->getSpineItemsCount();
  if (recovering && !recovery) return "invalid_saved_progress";
  SplitChapterPositions source;
  const auto coords = filename ? source.load(*book) : SplitChapterPositions::State::Original;
  const auto mapped = [&] {
    GfxRenderer::FrameBufferLoan loan(renderer);
    return mapSyncPosition(book, renderer, remote, recovering ? 0 : saved.spineIndex, recovering ? 1 : saved.pageCount,
                           source, coords, recovering);
  }();
  if (!mapped || mapped->spineIndex < 0 || mapped->spineIndex >= book->getSpineItemsCount())
    return "position_mapping_failed";
  if (!comparing) {
    if (const auto* error = saveMappedPosition(*book, *mapped, snapshot)) return error;
    applied = true;
    response["applied"] = true;
    response["settled"] = false;
    return nullptr;
  }
  const char* choice = "ask";
  if (!recovering && !local.isNull()) {
    if (match)
      choice = "match";
    else if (KOREADER_STORE.getSyncBehavior() == KOReaderSyncBehavior::SMART)
      choice = local.as<float>() > remotePct ? "reader" : "server";
  }
  response["choice"] = choice;
  return nullptr;
}

const char* inspectBook(JsonObjectConst request, JsonDocument& response, PositionOp op, GfxRenderer& renderer,
                        HalStorage::MutationSnapshot& cardSnapshot, bool& applied) {
  const auto raw = request["path"].as<JsonString>();
  if (!raw || raw.size() > 255) return "invalid_book";
  std::string path(raw.c_str(), raw.size());
  if (path.find('\0') != path.npos || !publicCardPath(path, protectedpaths::PathAccess::Read) ||
      !FsHelpers::hasEpubExtension(path) || !resolveStoredPathSpelling(path, false) ||
      !publicCardPath(path, protectedpaths::PathAccess::Read))
    return "invalid_book";

  progress_record::Fields saved;
  const auto result = epubposition::load(Epub::cachePathForFilePath(path, "/.crosspoint"), saved);
  if (result == epubposition::Result::Unavailable) return "invalid_saved_progress";
  const bool hasSaved = result == epubposition::Result::Loaded;
  const bool recovery = request["allow_recovery"] | false;
  if (!hasSaved && !recovery) return "no_saved_progress";
  const bool filename = KOREADER_STORE.getMatchMethod() == DocumentMatchMethod::FILENAME;
  const auto id = filename ? KOReaderDocumentId::calculateFromFilename(path) : KOReaderDocumentId::calculate(path);
  if (id.empty()) return "document_id_failed";
  uint8_t mac[6];
  if (esp_efuse_mac_get_default(mac) != 0) return "device_id_failed";
  char reader[22];
  snprintf(reader, sizeof(reader), "crossink-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  const uint32_t snapshot = hasSaved ? revision(saved) : 0;
  if (op != PositionOp::Export) {
    if (!matchesText(request["document"], id) || !matchesText(request["device_id"], reader) ||
        !request["revision"].is<uint32_t>() || request["revision"].as<uint32_t>() != snapshot ||
        (recovery && (!request["has_saved"].is<bool>() || request["has_saved"].as<bool>() != hasSaved)))
      return "reader_changed";
    if (op == PositionOp::Settle) {
      if (!saved.hasPageCount || saved.pageNumber >= saved.pageCount) return "invalid_saved_progress";
      // This fork has no parked or pending Wi-Fi position queue to retire.
      response["settled"] = false;
      return nullptr;
    }
    return mapBookRequest(request, response, path, saved, recovery, filename, renderer, op, cardSnapshot, applied);
  }
  response["device_id"] = std::string(reader);
  response["document"] = id;
  response["revision"] = snapshot;
  response["match_method"] = filename ? "filename" : "binary";
  if (recovery) response["has_saved"] = hasSaved;
  if (!saved.hasPageCount || saved.pageNumber >= saved.pageCount) {
    if (!recovery) return "position_mapping_failed";
    response["local_unavailable"] = true;
    return nullptr;
  }
  std::shared_ptr<Epub> book = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
  if (!book) return "low_memory";
  if (!book->load(false, true)) {
    if (!recovery) return "position_mapping_failed";
    response["local_unavailable"] = true;
    return nullptr;
  }
  if (saved.spineIndex >= book->getSpineItemsCount()) {
    if (!recovery) return "position_mapping_failed";
    response["local_unavailable"] = true;
    return nullptr;
  }
  CrossPointPosition position{saved.spineIndex, saved.pageNumber, saved.pageCount, saved.visibleTextOffset,
                              saved.hasVisibleTextOffset};
  auto mapped = ProgressMapper::toSavedProgress(book, position);
  if (mapped.xpath.empty() || !std::isfinite(mapped.percentage) || mapped.percentage < 0 || mapped.percentage > 1)
    return "position_mapping_failed";
  bool split = false;
  if (filename) {
    const auto state = SplitChapterPositions::mapForFilename(*book, mapped.structuralXPath, mapped.xpath);
    if (state == SplitChapterPositions::State::Unavailable) return "position_mapping_failed";
    split = state == SplitChapterPositions::State::Split;
  }
  if (mapped.xpath.size() > 4096) return "position_mapping_failed";
  response["progress"] = mapped.xpath;
  response["percentage"] = mapped.percentage;
  response["device"] = "CrossPoint";
  if (!split && KOREADER_STORE.supportsRichProgress()) {
    auto rich = response["position"].to<JsonObject>();
    rich["pctQ"] = uint32_t(mapped.percentage * 1000000.0f + 0.5f);
    rich["spine"] = saved.spineIndex;
    rich["page"] = saved.pageNumber;
    rich["pages"] = saved.pageCount;
    if (mapped.xpath.size() <= 120) rich["xpath"] = mapped.xpath;
  }
  if (KOREADER_STORE.getSendMetadata()) {
    const auto limited = [](const std::string& s) {
      return s.substr(0, utf8SafeTruncateBuffer(s.c_str(), std::min<size_t>(s.size(), 255)));
    };
    auto meta = response["metadata"].to<JsonObject>();
    meta["filename"] = path.substr(path.rfind('/') + 1);
    meta["title"] = limited(book->getTitle());
    meta["authors"] = limited(book->getAuthor());
  }
  return nullptr;
}
}  // namespace

bool answerProgress(const uint8_t* input, size_t length, bool (*write)(std::string_view), GfxRenderer& renderer,
                    bool& applied) {
  serialization::BoundedJsonAllocator<32 * 1024, serialization::PsramJsonHeap> allocator;
  JsonDocument response(&allocator);
  {
    JsonDocument request(&allocator);
    const auto parsed = deserializeJson(request, input, length);
    if (parsed == DeserializationError::NoMemory) return write("ERR:low_memory\n");
    if (parsed || !request.is<JsonObject>()) return write("ERR:sync_json\n");
    const auto op = request["op"].as<JsonString>();
    const char* error = "unknown_operation";
    const std::string_view operation = op ? std::string_view(op.c_str(), op.size()) : std::string_view{};
    if (operation == "books" || operation == "extras_books") {
      error = listProgressBooks(request.as<JsonObjectConst>(), response, operation == "extras_books");
    } else if (operation == "export" || operation == "compare" || operation == "apply" || operation == "settle") {
      const auto action = operation == "export"    ? PositionOp::Export
                          : operation == "compare" ? PositionOp::Compare
                          : operation == "apply"   ? PositionOp::Apply
                                                   : PositionOp::Settle;
      RenderLock lock;
      HalStorage::MutationSnapshot snapshot;
      if (Storage.beginMutationSnapshot(snapshot)) {
        error = inspectBook(request.as<JsonObjectConst>(), response, action, renderer, snapshot, applied);
        if (action != PositionOp::Apply && !error && !Storage.mutationSnapshotUnchanged(snapshot))
          error = "reader_changed";
      } else {
        error = "reader_changed";
      }
    }
    if (error) {
      response.clear();
      response["error"] = error;
    }
  }
  const auto size = measureJson(response);
  if (response.overflowed() || !size || size > 12288) return write("ERR:sync_response_size\n");
  char header[24];
  const auto prefix = snprintf(header, sizeof(header), "SYNC:%u\n", unsigned(size));
  auto frame = HalMemory::allocatePsram(prefix + size + 4);
  if (!frame) return write("ERR:low_memory\n");
  memcpy(frame.get(), header, prefix);
  auto* json = frame.get() + prefix;
  if (serializeJson(response, json, size + 1) != size) return write("ERR:sync_response_size\n");
  const auto crc = esp_rom_crc32_le(0, json, size);
  for (int j = 0; j < 4; ++j) json[size + j] = static_cast<uint8_t>(crc >> (8 * j));
  return write({reinterpret_cast<const char*>(frame.get()), prefix + size + 4});
}
}  // namespace usbserial
