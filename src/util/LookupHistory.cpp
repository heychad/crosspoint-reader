#include "LookupHistory.h"

#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Utf8.h>

#include <algorithm>
#include <array>

// Find the last complete record after an interrupted append. Normally one read
// at EOF is enough. Keep every completed line, including legacy CRLF records.
static bool findAppendOffset(HalFile& file, size_t& offset) {
  offset = file.fileSize();
  if (file.hasError()) return false;
  if (!offset) return true;
  std::array<char, 128> tail;
  size_t end = offset;
  while (end) {
    const size_t count = std::min(end, tail.size());
    end -= count;
    if (!file.seekSet(end) || file.read(tail.data(), count) != static_cast<int>(count)) return false;
    for (size_t i = count; i > 0; --i) {
      if (tail[i - 1] != '\n' && tail[i - 1] != '\r') continue;
      const size_t complete = end + i;
      if (complete != offset && (!file.truncate(complete) || !file.sync())) return false;
      offset = complete;
      return file.seekSet(offset);
    }
  }
  offset = 0;
  return file.truncate(0) && file.sync() && file.seekSet(0);
}

bool lookuphistory::append(const std::string& cachePath, const std::string& word, Status status,
                           const std::string& source) {
  if (cachePath.empty() || word.empty() || word.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
      source.find_first_of("\r\n\t|\0", 0, 5) != std::string::npos)
    return false;
  const auto path = cachePath + "/dictionary_history.txt";
  // CrossInk can leave its previous complete file under .bak during deletion.
  // Recover that file before creating a new history at the original name.
  const auto presence = Storage.lookupPath(path.c_str());
  if (presence == HalStorage::PathStatus::Failed) return false;
  if (presence == HalStorage::PathStatus::Missing) {
    const auto backup = path + ".bak";
    const auto saved = Storage.lookupPath(backup.c_str());
    if (saved == HalStorage::PathStatus::Failed) return false;
    if (saved == HalStorage::PathStatus::Present) {
      auto previous = Storage.openChecked(backup.c_str());
      if (!previous || previous.isDirectory() || !previous.close() || !Storage.rename(backup.c_str(), path.c_str()))
        return false;
    }
  }
  auto file = Storage.openChecked(path.c_str(), O_RDWR | O_CREAT);
  if (!file || file.isDirectory()) return false;
  size_t offset = 0;
  bool saved = findAppendOffset(file, offset);
  if (saved) {
    const char suffix[] = {'|', static_cast<char>(status)};
    saved =
        file.write(word.data(), word.size()) == word.size() && file.write(suffix, sizeof(suffix)) == sizeof(suffix) &&
        (source.empty() || (file.write("\t", 1) == 1 && file.write(source.data(), source.size()) == source.size())) &&
        file.write("\n", 1) == 1 && file.sync();
    if (!saved && (!file.truncate(offset) || !file.sync())) LOG_ERR("LH", "Failed to roll back history append");
  }
  const bool closed = file.close();
  return saved && closed;
}

namespace {
constexpr uint32_t HASH_START = 2166136261u;
uint32_t hashByte(uint32_t hash, const char byte) { return (hash ^ static_cast<uint8_t>(byte)) * 16777619u; }

bool openHistory(const std::string& cache, HalFile& file) {
  auto path = cache + "/dictionary_history.txt";
  auto state = Storage.lookupPath(path.c_str());
  if (state == HalStorage::PathStatus::Missing) {
    path += ".bak";
    state = Storage.lookupPath(path.c_str());
  }
  if (state == HalStorage::PathStatus::Missing) return true;
  if (state == HalStorage::PathStatus::Failed) return false;
  file = Storage.openChecked(path.c_str());
  return file && !file.isDirectory();
}

// Walk backward so opening a book with years of lookups reads only the newest 50.
bool scanFile(HalFile& file, const bool legacy, lookuphistory::Recent& recent) {
  const size_t fileLength = file.fileSize();
  size_t cursor = fileLength;
  if (file.hasError()) return false;
  size_t end = cursor, separator = cursor;
  uint32_t hash = HASH_START;
  bool terminated = false;
  const auto retain = [&](size_t start) {
    const size_t wordEnd = separator < end && end - separator > 1 ? separator : end;
    if (wordEnd == start) return true;
    auto& row = recent.rows[recent.count];
    const size_t size = std::min(wordEnd - start, sizeof(row.label) - 1);
    if (!file.seekSet(start) || file.read(row.label, size) != static_cast<int>(size)) return false;
    row.label[utf8SafeTruncateBuffer(row.label, static_cast<int>(size))] = '\0';
    row.status = lookuphistory::Status::NotFound;
    if (wordEnd != end) {
      if (!file.seekSet(separator + 1)) return false;
      const int code = file.read();
      if (code < 0) return false;
      if (code == 'D' || code == 'T' || code == 'Y' || code == 'S')
        row.status = static_cast<lookuphistory::Status>(code);
    }
    row.fileLength = fileLength;
    row.start = start;
    row.length = end - start;
    row.fingerprint = hash;
    row.legacy = legacy;
    ++recent.count;
    return true;
  };
  std::array<char, 192> bytes;
  while (cursor && recent.count < recent.rows.size()) {
    const size_t n = std::min(cursor, bytes.size());
    cursor -= n;
    if (!file.seekSet(cursor) || file.read(bytes.data(), n) != static_cast<int>(n)) return false;
    for (size_t i = n; i > 0; --i) {
      const auto at = cursor + i - 1;
      const char byte = bytes[i - 1];
      if (byte == '\n' || byte == '\r') {
        if (terminated && at + 1 < end && !retain(at + 1)) return false;
        if (recent.count == recent.rows.size()) return true;
        terminated = true;
        separator = end = at;
        hash = HASH_START;
      } else if (terminated) {
        if (byte == '|' && separator == end) separator = at;
        hash = hashByte(hash, byte);
      }
    }
  }
  return !terminated || !end || recent.count == recent.rows.size() || retain(0);
}
}  // namespace

bool lookuphistory::load(const std::string& cache, const std::string& olderCache, Recent& recent) {
  recent.count = 0;
  for (bool legacy : {false, true}) {
    const auto& directory = legacy ? olderCache : cache;
    if (directory.empty() || (legacy && directory == cache) || recent.count == recent.rows.size()) continue;
    HalFile file;
    const bool opened = openHistory(directory, file);
    const bool scanned = opened && (!file || scanFile(file, legacy, recent));
    const bool closed = !file || file.close();
    if (!scanned || !closed) {
      recent.count = 0;
      return false;
    }
  }
  return true;
}

bool lookuphistory::readEntry(const std::string& cache, const Row& row, std::string& word, std::string& source) {
  word.clear();
  source.clear();
  HalFile file;
  if (!openHistory(cache, file) || !file || !file.seekSet(row.start)) return false;
  const auto heap = HalMemory::getDefaultHeap();
  constexpr size_t reserve = 8192;
  if (!row.length || heap.largestBlockBytes <= reserve || row.length >= heap.largestBlockBytes - reserve) return false;
  word.resize(row.length);
  const bool read = file.read(word.data(), row.length) == static_cast<int>(row.length);
  const bool closed = file.close();
  if (!read || !closed || word.find_first_of("\r\n\0", 0, 3) != std::string::npos) return false;
  uint32_t hash = HASH_START;
  for (auto it = word.rbegin(); it != word.rend(); ++it) hash = hashByte(hash, *it);
  if (hash != row.fingerprint) return false;
  const auto separator = word.rfind('|');
  if (separator != std::string::npos && word.size() - separator > 1) {
    if (word.size() - separator > 3 && word[separator + 2] == '\t') {
      // Firmware dictionary base paths fit in 160 bytes including their suffix.
      if (word.size() - separator - 3 >= 160) return false;
      source = word.substr(separator + 3);
    }
    word.resize(separator);
  }
  return !word.empty();
}

namespace {
bool removeScratch(const std::string& path, const std::string& keep, const std::string& other) {
  const auto state = Storage.lookupPath(path.c_str());
  if (state == HalStorage::PathStatus::Missing) return true;
  if (state != HalStorage::PathStatus::Present) return false;
  // Leftovers can come from an interrupted FAT rename. Keep both entries if their storage overlaps.
  const auto otherState = Storage.lookupPath(other.c_str());
  if (otherState == HalStorage::PathStatus::Failed || !Storage.distinctClippingChains(path.c_str(), keep.c_str()) ||
      (otherState == HalStorage::PathStatus::Present && !Storage.distinctClippingChains(path.c_str(), other.c_str())))
    return false;
  return Storage.remove(path.c_str());
}

bool copyRange(HalFile& input, HalFile& output, size_t offset, size_t count) {
  if (!input.seekSet(offset)) return false;
  std::array<char, 256> buffer;
  while (count) {
    const size_t n = std::min(count, buffer.size());
    if (input.read(buffer.data(), n) != static_cast<int>(n) || output.write(buffer.data(), n) != n) return false;
    count -= n;
  }
  return true;
}

bool eraseLookup(const std::string& cache, const lookuphistory::Row& row) {
  const auto path = cache + "/dictionary_history.txt";
  const auto backup = path + ".bak";
  const auto stage = path + ".tmp";
  std::string word, source;
  if (!lookuphistory::readEntry(cache, row, word, source)) return false;

  const auto state = Storage.lookupPath(path.c_str());
  if (state == HalStorage::PathStatus::Failed ||
      (state == HalStorage::PathStatus::Missing && !Storage.rename(backup.c_str(), path.c_str())))
    return false;
  auto input = Storage.openChecked(path.c_str());
  if (!input || input.isDirectory() || input.fileSize() != row.fileLength || input.hasError() ||
      row.start >= row.fileLength || row.length >= row.fileLength - row.start)
    return false;
  if (row.start) {
    if (!input.seekSet(row.start - 1)) return false;
    const int before = input.read();
    if (before != '\r' && before != '\n') return false;
  }
  size_t after = row.start + row.length;
  if (!input.seekSet(after)) return false;
  const int delimiter = input.read();
  if (delimiter != '\r' && delimiter != '\n') return false;
  ++after;
  if (delimiter == '\r' && after < row.fileLength) {
    const int next = input.read();
    if (next < 0) return false;
    if (next == '\n') ++after;
  }
  if (!removeScratch(stage, path, backup)) return false;
  auto output = Storage.openChecked(stage.c_str(), O_RDWR | O_CREAT | O_EXCL);
  if (!output) return false;
  const bool copied = copyRange(input, output, 0, row.start) &&
                      copyRange(input, output, after, row.fileLength - after) && output.sync() &&
                      output.fileSize() == row.fileLength - (after - row.start) && !output.hasError();
  const bool outClosed = output.close();
  const bool inClosed = input.close();
  if (!copied || !outClosed || !inClosed || !removeScratch(backup, path, stage) ||
      !Storage.rename(path.c_str(), backup.c_str()))
    return false;
  if (!Storage.rename(stage.c_str(), path.c_str())) {
    if (Storage.lookupPath(path.c_str()) == HalStorage::PathStatus::Missing)
      Storage.rename(backup.c_str(), path.c_str());
    return false;
  }
  if (!Storage.remove(backup.c_str())) LOG_ERR("LH", "Deleted entry; previous history remains in backup");
  return true;
}
}  // namespace

bool lookuphistory::removeEntry(const std::string& cache, const Row& row) {
  struct Request {
    const std::string& cache;
    const Row& row;
  } request{cache, row};
  return Storage.withStorageLock(
      [](void* context) {
        const auto& r = *static_cast<Request*>(context);
        return eraseLookup(r.cache, r.row);
      },
      &request);
}
