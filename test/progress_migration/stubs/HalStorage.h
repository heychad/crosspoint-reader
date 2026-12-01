#pragma once
#include <fcntl.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

class HalFile {
 public:
  const std::vector<uint8_t>* bytes = nullptr;
  bool shortRead = false;
  bool closeOk = true;
  explicit operator bool() const { return bytes != nullptr; }
  bool isDirectory() const { return false; }
  uint64_t fileSize64() const { return bytes->size(); }
  size_t fileSize() const { return bytes->size(); }
  bool hasError() const { return false; }
  bool close() { return closeOk; }
  int read(void* out, size_t capacity) {
    auto n = std::min(capacity, bytes->size());
    if (shortRead && n) --n;
    if (n) std::memcpy(out, bytes->data(), n);
    return static_cast<int>(n);
  }
};

class HalStorage {
 public:
  enum class PathStatus { Failed, Present, Missing };
  std::optional<std::vector<uint8_t>> record, backup;
  bool shortRead = false, canOpen = true, closeOk = true, locked = true;
  bool independent = true;
  bool distinctMoveChains(const char*, const char*) { return independent; }
  auto& slot(const std::string& path) { return path.ends_with(".bak") ? backup : record; }
  bool openFileForRead(const char*, const std::string& path, HalFile& f) {
    auto& src = slot(path);
    if (!canOpen || !src) return false;
    f = {&*src, shortRead, closeOk};
    return true;
  }
  HalFile openChecked(const char* path, int flags) {
    HalFile f;
    if (flags == O_RDONLY) openFileForRead("test", path, f);
    return f;
  }
  PathStatus lookupPath(const char* path) { return slot(path) ? PathStatus::Present : PathStatus::Missing; }
  bool withStorageLock(bool (*operation)(void*), void* ctx) { return locked && operation(ctx); }
};
inline HalStorage Storage;
