#pragma once
#include <cstdint>
#include <string>

namespace usbserial::replacement {
struct FileId {
  uint64_t bytes = 0;
  uint32_t cluster = 0;
  bool operator==(const FileId&) const = default;
};
// Resolve FAT spelling before computing the path-keyed reading cache.
bool resolveExisting(std::string& path, FileId& id);
// Called while the storage lock is held. Once sealed, recovery owns the staged file.
bool publishNew(const std::string& path, uint32_t bytes, uint32_t crc, bool& ownsStage);
bool install(const std::string& path, const FileId& old, uint32_t bytes, uint32_t crc, bool& ownsStage);
bool recover();
// Field checks are read-only. Call under the storage lock before editing reading state.
bool journalClear();
}  // namespace usbserial::replacement
