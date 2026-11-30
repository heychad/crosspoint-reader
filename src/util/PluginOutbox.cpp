#include "PluginOutbox.h"

#include <CredentialIntegrity.h>
#include <HalStorage.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace pluginoutbox {
namespace {
using Status = HalStorage::PathStatus;

// Short FAT names let a commit marker be created in a single directory entry.
struct RecoveryPath {
  char data[32], marker[32];
  explicit RecoveryPath(const std::string& path) {
    const auto key = static_cast<unsigned long>(credential_integrity::crc32(path));
    std::snprintf(data, sizeof(data), "/.crosspoint/%08lX.EQD", key);
    std::snprintf(marker, sizeof(marker), "/.crosspoint/%08lX.EQM", key);
  }
};

bool matches(const char* path, std::string_view bytes, std::string_view prefix = {}) {
  auto file = Storage.openChecked(path, O_RDONLY);
  if (!file) return false;
  bool equal = !file.isDirectory() && file.fileSize64() == prefix.size() + bytes.size();
  char buffer[128];
  for (auto segment : {prefix, bytes}) {
    while (equal && !segment.empty()) {
      const auto count = std::min(sizeof(buffer), segment.size());
      equal = file.read(buffer, count) == static_cast<int>(count) && !std::memcmp(segment.data(), buffer, count);
      segment.remove_prefix(count);
    }
  }
  return file.close() && equal;
}

bool writeChecked(const char* path, std::string_view bytes, std::string_view prefix = {}) {
  auto file = Storage.openChecked(path, O_WRONLY | O_CREAT);
  if (!file) return false;
  const bool wroteHeader =
      prefix.empty() || file.write(reinterpret_cast<const uint8_t*>(prefix.data()), prefix.size()) == prefix.size();
  const bool written = wroteHeader &&
                       file.write(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()) == bytes.size() &&
                       file.truncate(prefix.size() + bytes.size()) && file.sync();
  const bool closed = file.close();
  return written && closed && matches(path, bytes, prefix);
}
bool independentOrMissing(const char* live, const char* data) {
  const auto status = Storage.lookupPath(data);
  return status == Status::Missing || (status == Status::Present && Storage.distinctMoveChains(live, data));
}

constexpr size_t HEADER_CAP = 96;

bool headerFor(char (&header)[HEADER_CAP], const std::string& path, std::string_view bytes) {
  const auto crc = static_cast<unsigned long>(credential_integrity::crc32(bytes));
  const int size = std::snprintf(header, sizeof(header), "Q1 %08lX %s\n", crc, path.c_str());
  return size > 0 && static_cast<size_t>(size) < sizeof(header);
}

bool recover(const std::string& path, const RecoveryPath& previous) {
  const auto marked = Storage.lookupPath(previous.marker);
  if (marked == Status::Missing) return true;
  if (marked != Status::Present || !matches(previous.marker, {}) || !Storage.moveChainEligible(previous.data))
    return false;
  // The marker is created only after readback. The full path distinguishes hash collisions.
  std::string record;
  if (!Storage.readFileToString("PEVT", previous.data, MAX_BYTES + MAX_LINE + HEADER_CAP, record)) return false;
  const auto newline = record.find('\n');
  if (newline < 13 || newline >= HEADER_CAP || newline + 1 == record.size() || record.compare(0, 3, "Q1 ") != 0 ||
      record[11] != ' ')
    return false;
  if (record.compare(12, newline - 12, path) != 0) return true;
  const auto original = std::string_view(record).substr(newline + 1);
  char expected[HEADER_CAP];
  if (original.size() > MAX_BYTES + MAX_LINE || !headerFor(expected, path, original) ||
      record.compare(0, newline + 1, expected) != 0)
    return false;
  const auto live = Storage.lookupPath(path.c_str());
  if (live == Status::Failed || (live == Status::Present && !Storage.distinctMoveChains(path.c_str(), previous.data)))
    return false;
  if (!writeChecked(path.c_str(), original) || !Storage.remove(previous.marker)) return false;
  Storage.remove(previous.data);  // An interrupted cleanup leaves one reusable slot.
  return true;
}
}  // namespace

bool read(const std::string& path, std::string& out) {
  out.clear();
  struct Read {
    const std::string& path;
    std::string& out;
  } request{path, out};
  return Storage.withStorageLock(
      [](void* raw) {
        const auto& q = *static_cast<Read*>(raw);
        const RecoveryPath previous(q.path);
        return recover(q.path, previous) && Storage.readFileToString("PEVT", q.path, MAX_BYTES + MAX_LINE, q.out);
      },
      &request);
}

bool append(const std::string& path, const std::string& line) {
  if (line.empty() || line.size() > MAX_LINE) return false;
  struct Append {
    const std::string& path;
    const std::string& line;
  } request{path, line};
  return Storage.withStorageLock(
      [](void* raw) {
        const auto& q = *static_cast<Append*>(raw);
        const RecoveryPath previous(q.path);
        if (!recover(q.path, previous)) return false;
        auto file = Storage.openChecked(q.path.c_str(), O_WRONLY | O_CREAT | O_APPEND);
        if (!file) return false;
        // Preserve the existing drop-oldest policy for a full queue.
        if (file.fileSize64() > MAX_BYTES) {
          if (!file.close() || !Storage.remove(q.path.c_str())) return false;
          file = Storage.openChecked(q.path.c_str(), O_WRONLY | O_CREAT | O_APPEND);
          if (!file) return false;
        }
        const auto before = file.fileSize64();
        const bool written =
            file.write(reinterpret_cast<const uint8_t*>(q.line.data()), q.line.size()) == q.line.size();
        if (!written) file.truncate(before);
        const bool synced = file.sync();
        return file.close() && written && synced;
      },
      &request);
}

bool acknowledge(const std::string& path, const std::string& snapshot, size_t consumed) {
  if (!consumed || consumed > snapshot.size() || snapshot.size() > MAX_BYTES + MAX_LINE) return false;
  struct Ack {
    const std::string& path;
    const std::string& snapshot;
    size_t consumed;
  } request{path, snapshot, consumed};
  return Storage.withStorageLock(
      [](void* raw) {
        const auto& q = *static_cast<Ack*>(raw);
        const RecoveryPath previous(q.path);
        // Delivery runs outside the storage lock. A concurrent append keeps the entire queue for retry.
        if (!recover(q.path, previous) || !matches(q.path.c_str(), q.snapshot)) return false;
        if (q.consumed == q.snapshot.size()) return Storage.remove(q.path.c_str());

        char header[HEADER_CAP];
        if (Storage.lookupPath(previous.marker) != Status::Missing || !headerFor(header, q.path, q.snapshot) ||
            !independentOrMissing(q.path.c_str(), previous.data) || !writeChecked(previous.data, q.snapshot, header) ||
            !Storage.distinctMoveChains(q.path.c_str(), previous.data))
          return false;

        auto marker = Storage.openChecked(previous.marker, O_WRONLY | O_CREAT | O_EXCL);
        if (!marker) return false;
        const bool synced = marker.sync();
        const bool closed = marker.close();
        if (!synced || !closed || Storage.lookupPath(previous.marker) != Status::Present) return false;
        if (!writeChecked(q.path.c_str(), std::string_view(q.snapshot).substr(q.consumed)) ||
            !Storage.remove(previous.marker))
          return false;
        Storage.remove(previous.data);
        return true;
      },
      &request);
}
}  // namespace pluginoutbox
