#include "UsbProgressBooks.h"

#include <Arduino.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Memory.h>

#include <bitset>
#include <charconv>
#include <new>

#include "UsbSerialPath.h"
#include "activities/reader/EpubSavedPosition.h"
#include "network/sync/PathDirectoryScan.h"

namespace usbserial {
namespace {
constexpr char CACHE[] = "/.crosspoint";
constexpr unsigned BUCKETS = 2048;
enum class Walk { CacheNames, Saved, All };

bool cacheBucket(std::string_view name, size_t& bucket) {
  constexpr size_t prefix = sizeof("epub_") - 1;
  if (name.size() <= prefix || strncasecmp(name.data(), "epub_", prefix)) return false;
  uint64_t hash;
  const char* end = name.data() + name.size();
  const auto parsed = std::from_chars(name.data() + prefix, end, hash);
  if (parsed.ec != std::errc() || parsed.ptr != end) return false;
  bucket = hash % BUCKETS;
  return true;
}

class BookWalk {
 public:
  explicit BookWalk(bool extras) : mode(extras ? Walk::All : Walk::CacheNames) {}
  BookWalk(const BookWalk&) = delete;
  BookWalk& operator=(const BookWalk&) = delete;
  ~BookWalk() {
    while (top) pop();
  }
  const char* start() {
    if (!Storage.beginMutationSnapshot(snapshot)) return "book_scan_failed";
    if (mode == Walk::CacheNames) {
      const auto state = Storage.lookupPath(CACHE);
      if (state == HalStorage::PathStatus::Missing) return nullptr;
      if (state != HalStorage::PathStatus::Present) return "book_scan_failed";
      return push(CACHE) ? nullptr : "low_memory";
    }
    return push("/") ? nullptr : "low_memory";
  }
  bool allBooks() const { return mode == Walk::All; }
  uint32_t next = 0, lastPage = 0;

  const char* page(JsonDocument& response) {
    auto books = response["books"].to<JsonArray>();
    const auto start = millis();
    for (unsigned i = 0; top && i < 32 && books.size() < 4; ++i) {
      if (i && uint32_t(millis() - start) >= 100) break;
      const auto step = top->scan.step();
      if (step == wirecheck::ScanResult::Failed) return "book_scan_failed";
      if (step == wirecheck::ScanResult::Complete) {
        pop();
        if (mode == Walk::CacheNames && candidates.any()) {
          mode = Walk::Saved;
          if (!push("/")) return "low_memory";
        }
      } else if (!child.empty()) {
        // Keep the parent cursor at its next record while traversing a child.
        if (!push(std::move(child))) return "low_memory";
        child.clear();
      } else if (!book.empty()) {
        if (!books.add(book)) return "low_memory";
        book.clear();
      }
    }
    if (!Storage.mutationSnapshotUnchanged(snapshot)) return "book_scan_failed";
    response["done"] = !top;
    response["next"] = ++next;
    if (response.overflowed()) return "low_memory";
    lastPage = millis();
    return nullptr;
  }

 private:
  struct Frame {
    Frame* parent;
    std::string path;
    wirecheck::PathDirectoryScan scan;
    Frame(Frame* parent, std::string path, BookWalk& walk)
        : parent(parent),
          path(std::move(path)),
          scan(Storage, walk.snapshot, this->path.c_str(), {&walk, active, visit}) {}
  };
  // One FAT/exFAT decoder and buffered cursor per open level, in PSRAM. Popping releases it immediately.
  bool push(std::string path) {
    auto memory = HalMemory::allocatePsram(sizeof(Frame));
    if (!memory) return false;
    top = ::new (memory.release()) Frame(top, std::move(path), *this);
    return true;
  }
  void pop() {
    auto* frame = top;
    top = frame->parent;
    frame->~Frame();
    HalMemory::PsramDeleter{}(reinterpret_cast<uint8_t*>(frame));
  }
  static bool active(void*) { return true; }
  static bool visit(void* self, const wirecheck::DirectoryEntry& entry) {
    return static_cast<BookWalk*>(self)->entry(entry);
  }
  bool entry(const wirecheck::DirectoryEntry& item) {
    std::string_view name(item.name);
    size_t bucket;
    if (mode == Walk::CacheNames) {
      if (item.directory && cacheBucket(name, bucket)) candidates.set(bucket);
      return true;
    }
    const auto& dir = top->path;
    if ((dir == "/" ? 1 : dir.size() + 1) + name.size() > 255 || !visible(name, false)) return true;
    std::string path = dir;
    if (path != "/") path += '/';
    path += name;
    if (!publicCardPath(path, protectedpaths::PathAccess::Read)) return true;
    if (item.directory) {
      child = std::move(path);
      return true;
    }
    if (!FsHelpers::hasEpubExtension(path) && !(mode == Walk::All && FsHelpers::hasXtcExtension(path))) return true;
    if (mode == Walk::Saved) {
      const auto cache = Epub::cachePathForFilePath(path, CACHE);
      if (!cacheBucket(std::string_view(cache).substr(cache.rfind('/') + 1), bucket)) return false;
      if (!candidates.test(bucket)) return true;
      progress_record::Fields position;
      const auto result = epubposition::load(cache, position);
      if (result == epubposition::Result::Unavailable) return false;
      if (result == epubposition::Result::Missing || !position.hasPageCount ||
          position.pageNumber >= position.pageCount)
        return true;
    }
    book = std::move(path);
    return true;
  }
  Walk mode;
  // A collision costs a position lookup. Only a valid saved record can put an EPUB in the response.
  std::bitset<BUCKETS> candidates;
  HalStorage::MutationSnapshot snapshot{};
  Frame* top = nullptr;
  std::string book, child;
};

std::unique_ptr<BookWalk> walk;
}  // namespace

void resetProgressBooks() { walk.reset(); }
void expireProgressBooks(bool home) {
  if (walk && (!home || uint32_t(millis() - walk->lastPage) >= 30000)) resetProgressBooks();
}

const char* listProgressBooks(JsonObjectConst request, JsonDocument& response, bool extras) {
  if (!request["cursor"].is<uint32_t>()) return "invalid_cursor";
  const auto cursor = request["cursor"].as<uint32_t>();
  if (cursor == 0) {
    resetProgressBooks();
    walk = makeUniqueNoThrow<BookWalk>(extras);
    if (!walk) return "low_memory";
    if (const auto* error = walk->start()) {
      resetProgressBooks();
      return error;
    }
  } else if (!walk || walk->allBooks() != extras || walk->next != cursor) {
    return "invalid_cursor";
  }
  const char* error = walk->page(response);
  if (error || response["done"] == true) resetProgressBooks();
  return error;
}
}  // namespace usbserial
