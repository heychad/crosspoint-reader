#include "ReadingStatsStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <ZipFile.h>
#include <strings.h>

#include <array>
#include <cstring>

#include "BookTracking.h"

namespace {
HalStorage::PathStatus statsPresence(const std::string& path) {
  static constexpr std::array names = {"/stats_v5.bin", "/stats_v5.bin.tmp", "/stats_v5.bin.bak", "/stats_v4.bin",
                                       "/stats.bin"};
  const auto directory = Storage.lookupPath(path.c_str());
  if (directory != HalStorage::PathStatus::Present) return directory;
  bool present = false;
  for (const auto* name : names) {
    const auto status = Storage.lookupPath((path + name).c_str());
    if (status == HalStorage::PathStatus::Failed) return status;
    present |= status == HalStorage::PathStatus::Present;
  }
  return present ? HalStorage::PathStatus::Present : HalStorage::PathStatus::Missing;
}

bool preserveDisabledMarker(const std::string& destination) {
  const std::string marker = destination + "/reading_stats_off";
  const auto status = Storage.lookupPath(marker.c_str());
  if (status == HalStorage::PathStatus::Failed) return false;
  if (status == HalStorage::PathStatus::Present) {
    HalFile file = Storage.open(marker.c_str());
    if (!file) return false;
    const bool regular = !file.isDirectory();
    return file.close() && regular;
  }
  const auto directory = Storage.lookupPath(destination.c_str());
  if (directory == HalStorage::PathStatus::Failed ||
      (directory == HalStorage::PathStatus::Missing && !Storage.mkdir(destination.c_str())))
    return false;
  HalFile file = Storage.open(marker.c_str(), O_WRONLY | O_CREAT | O_EXCL);
  if (!file) return false;
  const uint8_t value = 1;
  const bool written = file.write(value) == 1;
  file.flush();
  const bool closed = file.close();
  if (!written || !closed) return false;
  HalFile check;
  if (!Storage.openFileForRead("STATS", marker, check)) return false;
  uint8_t actual = 0;
  const bool matches = check.fileSize() == 1 && check.read(&actual, 1) == 1 && actual == value;
  return check.close() && matches;
}

}  // namespace

std::string readingstats::bookDirectory(const std::string& cachePath) {
  const size_t slash = cachePath.find_last_of('/');
  return "/.crosspoint/reading_stats/" + cachePath.substr(slash == std::string::npos ? 0 : slash + 1);
}

namespace {
BookReadingStats loadHistory(const std::string& cachePath, const std::string& bookPath, bool* found,
                             BookReadingStats::LoadMode mode) {
  using readingstats::bookDirectory;
  const std::string directory = bookDirectory(cachePath);
  std::string legacy;
  if (cachePath.find("/epub_") != std::string::npos) {
    legacy = "/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(bookPath.data(), bookPath.size()));
  }
  // CrossInk's EPUB cache key is FNV-1a; CrossPoint keeps its existing std::hash identity.
  const std::array<std::string, 4> directories{directory, cachePath, legacy.empty() ? "" : bookDirectory(legacy),
                                               legacy};
  for (const auto& path : directories) {
    if (path.empty()) continue;
    const auto status = statsPresence(path);
    // In the older CrossInk directory, the qualified family wins over a
    // legacy unqualified copy. Native history in the current paths wins first.
    const bool crossInkCache = path == legacy || (legacy.empty() && path == cachePath);
    if (status != HalStorage::PathStatus::Failed && crossInkCache &&
        (status == HalStorage::PathStatus::Missing || path != cachePath)) {
      bool crossInkFound = false;
      auto imported = BookReadingStats::loadCrossInk(path, crossInkFound);
      if (crossInkFound) {
        if (found) *found = true;
        return imported;
      }
    }
    if (status == HalStorage::PathStatus::Missing) continue;
    if (found) *found = true;
    if (status == HalStorage::PathStatus::Present) return BookReadingStats::load(path, mode);
    BookReadingStats unavailable;
    unavailable.writable = false;
    return unavailable;
  }
  return {};
}
}  // namespace

std::optional<bool> readingstats::storedCompletion(const std::string& cachePath, const std::string& bookPath) {
  const auto stats = loadHistory(cachePath, bookPath, nullptr, BookReadingStats::LoadMode::ReadOnly);
  return stats.writable ? std::optional<bool>(stats.isCompleted) : std::nullopt;
}

BookReadingStats readingstats::loadBook(const std::string& cachePath, const std::string& bookPath, bool& enabled,
                                        bool* found, BookReadingStats::LoadMode mode, bool* trackingKnown) {
  if (found) *found = false;
  const auto trackingState = booktracking::state(cachePath, bookPath);
  enabled = trackingState == booktracking::State::Enabled;
  if (trackingKnown) *trackingKnown = trackingState != booktracking::State::Unknown;
  // A move requires a known marker state before any repair or migration writes.
  if (trackingKnown && !*trackingKnown) return {};
  return loadHistory(cachePath, bookPath, found, mode);
}

bool readingstats::saveBook(const std::string& directory, const BookReadingStats& stats) {
  if (!stats.writable) return false;
  const auto status = Storage.lookupPath(directory.c_str());
  if (status == HalStorage::PathStatus::Failed ||
      (status == HalStorage::PathStatus::Missing && !Storage.mkdir(directory.c_str())))
    return false;
  return stats.save(directory);
}

namespace {
struct ClosedDateEdit {
  const std::string& cachePath;
  const std::string& bookPath;
  bool started;
  const ReadingStatsDate& date;
  BookReadingStats& updated;
};

bool editClosedDateLocked(void* input) {
  auto& edit = *static_cast<ClosedDateEdit*>(input);
  if ((!edit.date.isValid() && (edit.date.year || edit.date.month || edit.date.day)) || edit.cachePath.empty() ||
      Storage.lookupPath(edit.bookPath.c_str()) != HalStorage::PathStatus::Present)
    return false;
  bool tracking = false, found = false, trackingKnown = false;
  auto current = readingstats::loadBook(edit.cachePath, edit.bookPath, tracking, &found,
                                        BookReadingStats::LoadMode::TransactionalEdit, &trackingKnown);
  if (!found || !trackingKnown || !current.writable) return false;
  if (edit.started) {
    current.startDate = edit.date;
    current.startDateManual = true;
  } else {
    current.finishedDate = edit.date;
    current.finishedDateManual = true;
  }
  if (!readingstats::saveBook(readingstats::bookDirectory(edit.cachePath), current)) return false;
  edit.updated = current;
  return true;
}
}  // namespace

bool readingstats::editClosedBookDate(const std::string& cachePath, const std::string& bookPath, bool started,
                                      const ReadingStatsDate& date, BookReadingStats& updated) {
  ClosedDateEdit edit{cachePath, bookPath, started, date, updated};
  return Storage.withStorageLock(editClosedDateLocked, &edit);
}

bool readingstats::preserveCache(const std::string& cachePath) {
  const std::string destination = bookDirectory(cachePath);
  const auto marker = Storage.lookupPath((cachePath + "/reading_stats_off").c_str());
  if (marker == HalStorage::PathStatus::Failed) return false;
  const auto cacheStats = statsPresence(cachePath);
  if (cacheStats == HalStorage::PathStatus::Failed) return false;
  const bool nativeFound = cacheStats == HalStorage::PathStatus::Present;
  bool crossInkFound = false;
  const auto imported = BookReadingStats::loadCrossInk(cachePath, crossInkFound);
  // Both kinds survive cache clearing. When they coexist, let loadBook pick
  // the right history for the current/legacy path before making a native copy.
  const bool copyNative = nativeFound && !crossInkFound;
  const bool copyCrossInk = crossInkFound && !nativeFound;
  if (copyNative || copyCrossInk) {
    const auto stats = copyNative ? BookReadingStats::load(cachePath) : imported;
    if (!stats.writable) return false;
    const auto destinationStats = statsPresence(destination);
    if (destinationStats == HalStorage::PathStatus::Failed) return false;
    if (destinationStats == HalStorage::PathStatus::Missing) {
      if (!saveBook(destination, stats)) return false;
    } else if (!BookReadingStats::load(destination).writable) {
      return false;
    }
  }
  if (marker == HalStorage::PathStatus::Present && !preserveDisabledMarker(destination)) return false;
  return true;
}

readingstats::BookMove::BookMove(const std::string& oldCache, const std::string& newCache,
                                 const std::string& oldBookPath)
    : oldCache(oldCache),
      oldBookPath(oldBookPath),
      source(bookDirectory(oldCache)),
      destination(bookDirectory(newCache)) {}

bool readingstats::BookMove::prepare() {
  if (!lease.acquire()) return false;
  const auto prepare = [](void* raw) { return static_cast<BookMove*>(raw)->prepareLocked(); };
  return Storage.withStorageLock(prepare, this);
}

bool readingstats::BookMove::prepareLocked() {
  bool enabled = true;
  bool found = false;
  bool trackingKnown = false;
  const auto imported =
      loadBook(oldCache, oldBookPath, enabled, &found, BookReadingStats::LoadMode::Repair, &trackingKnown);
  if (!trackingKnown) return false;
  const auto sourceStats = statsPresence(source);
  if (sourceStats == HalStorage::PathStatus::Failed) return false;
  if (found && (!imported.writable || (sourceStats == HalStorage::PathStatus::Missing && !saveBook(source, imported))))
    return false;
  if (!enabled && !preserveDisabledMarker(source)) return false;
  if (!preserveCache(oldCache)) return false;
  if (Storage.lookupPath(destination.c_str()) != HalStorage::PathStatus::Missing) return false;
  const auto sourceDirectory = Storage.lookupPath(source.c_str());
  if (sourceDirectory == HalStorage::PathStatus::Failed) return false;
  if (sourceDirectory == HalStorage::PathStatus::Missing) return true;
  const auto updatedSourceStats = statsPresence(source);
  if (updatedSourceStats == HalStorage::PathStatus::Failed) return false;
  if (updatedSourceStats == HalStorage::PathStatus::Present) {
    // The original cache retains a compatible recovery copy if rollback later fails.
    const auto stats = BookReadingStats::load(source);
    if (!stats.save(oldCache)) return false;
  }
  moved = Storage.rename(source.c_str(), destination.c_str());
  return moved;
}

readingstats::BookMove::~BookMove() {
  if (moved && !Storage.rename(destination.c_str(), source.c_str())) {
    LOG_ERR("STATS", "Could not roll back stats move; original cache retains the recovery copy");
  }
}

bool readingstats::clearReaderCache(const std::string& cachePath) {
  struct Context {
    const std::string& path;
  } context{cachePath};
  const auto clear = [](void* raw) {
    const auto& path = static_cast<Context*>(raw)->path;
    const auto status = Storage.lookupPath(path.c_str());
    if (status == HalStorage::PathStatus::Missing) return true;
    if (status == HalStorage::PathStatus::Failed) return false;
    auto directory = Storage.open(path.c_str());
    if (!directory || !directory.isDirectory()) return false;
    bool ok = true;
    char name[128];
    for (auto entry = directory.openNextFile(); entry; entry = directory.openNextFile()) {
      const size_t length = entry.getName(name, sizeof(name));
      const bool folder = entry.isDirectory();
      if (!entry.close()) {
        ok = false;
        break;
      }
      if (length >= sizeof(name) - 1) continue;
      if (length == 0) {
        ok = false;
        continue;
      }
      bool generated = false;
      if (folder) {
        generated = strcasecmp(name, "sections") == 0 || strcasecmp(name, "html") == 0;
      } else {
        static constexpr const char* files[] = {"book.bin",
                                                "spine.bin.tmp",
                                                "toc.bin.tmp",
                                                "css_rules.cache",
                                                "css_rules.cache.tmp",
                                                "css_rules.cache.bak",
                                                ".tmp.css",
                                                ".cover.jpg",
                                                ".cover.png",
                                                ".cover.gif",
                                                "cover.bmp",
                                                "cover_original.bmp",
                                                "cover_original_crop.bmp",
                                                "cover_legacy_v2.bmp",
                                                "cover_legacy_v2_crop.bmp"};
        for (const auto* file : files) generated |= strcasecmp(name, file) == 0;
        const size_t prefix = strncasecmp(name, "thumb_", 6) == 0 ? 6 : strncasecmp(name, "img_", 4) == 0 ? 4 : 0;
        if (prefix && length > prefix) {
          size_t at = prefix;
          while (at < length && name[at] >= '0' && name[at] <= '9') ++at;
          bool numeric = at > prefix;
          if (prefix == 4) {
            numeric = numeric && name[at] == '_';
            if (numeric) {
              const auto first = ++at;
              while (at < length && name[at] >= '0' && name[at] <= '9') ++at;
              numeric = at > first;
            }
          }
          if (numeric && at < length)
            generated |= strcasecmp(name + at, ".bmp") == 0 ||
                         (prefix == 4 && (strcasecmp(name + at, ".png") == 0 || strcasecmp(name + at, ".jpg") == 0 ||
                                          strcasecmp(name + at, ".jpeg") == 0 || strcasecmp(name + at, ".gif") == 0));
        }
      }
      if (generated) {
        const auto target = path + "/" + name;
        ok = (folder ? Storage.removeDir(target.c_str()) : Storage.remove(target.c_str())) && ok;
      }
    }
    return directory.close() && ok;
  };
  return Storage.withStorageLock(clear, &context);
}

bool readingstats::clearCache(const std::string& cachePath) {
  if (!Storage.exists(cachePath.c_str())) return true;
  if (!preserveCache(cachePath)) {
    LOG_ERR("STATS", "Keeping original statistics during cache invalidation");
  }
  auto directory = Storage.open(cachePath.c_str());
  if (!directory || !directory.isDirectory()) return false;
  char name[128];
  bool ok = true;
  for (auto entry = directory.openNextFile(); entry; entry = directory.openNextFile()) {
    const size_t length = entry.getName(name, sizeof(name));
    const bool isDirectory = entry.isDirectory();
    entry.close();
    if (length == 0 || length >= sizeof(name) - 1) {
      ok = false;
      continue;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
    // Keep all versions and transaction artifacts, including opaque future data.
    if (strncmp(name, "stats_v", 7) == 0 || strncmp(name, "stats.bin", 9) == 0 ||
        strncmp(name, "stats_origin.bin", 16) == 0 || strncmp(name, "stats_crossink-", 15) == 0 ||
        strncmp(name, "reading_stats_off", 17) == 0 || strncmp(name, "reader_prefs.json", 17) == 0 ||
        strncmp(name, "reader_settings.bin", 19) == 0 || strncasecmp(name, "dictionary_history.txt", 22) == 0)
      continue;
    const std::string path = cachePath + "/" + name;
    const bool removed = isDirectory ? Storage.removeDir(path.c_str()) : Storage.remove(path.c_str());
    ok = removed && ok;
  }
  directory.close();
  return ok;
}
