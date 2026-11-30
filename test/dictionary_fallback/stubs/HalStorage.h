#pragma once

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>

constexpr int O_WRITE = 1, O_CREAT = 2, O_TRUNC = 4, O_RDWR = 8, O_EXCL = 16;
namespace fs = std::filesystem;

class HalFile {
 public:
  HalFile() = default;
  HalFile(fs::path path, const char* mode) : path_(std::move(path)) {
    directory_ = fs::is_directory(path_);
    if (!directory_) file_.reset(std::fopen(path_.c_str(), mode));
  }
  explicit operator bool() const { return directory_ || file_ != nullptr; }
  bool isDirectory() const { return directory_; }
  void rewindDirectory() { iterator_ = fs::directory_iterator(path_); }
  HalFile openNextFile() {
    if (iterator_ == fs::directory_iterator{}) return {};
    const auto next = iterator_->path();
    ++iterator_;
    return {next, "rb"};
  }
  bool hasError() const { return path_ == faultDirectory; }
  size_t getName(char* out, size_t size) const {
    const auto name = path_.filename().string();
    if (name.size() >= size) return 0;
    std::memcpy(out, name.c_str(), name.size() + 1);
    return name.size();
  }
  int read() { return std::fgetc(file_.get()); }
  int read(void* out, size_t size) { return faultRead ? -1 : static_cast<int>(std::fread(out, 1, size, file_.get())); }
  size_t write(const void* bytes, size_t size) {
    if (failWriteAfter == 0) return 0;
    if (failWriteAfter > 0) --failWriteAfter;
    return std::fwrite(bytes, 1, size, file_.get());
  }
  size_t position() const { return std::ftell(file_.get()); }
  size_t fileSize() const { return fs::file_size(path_); }
  bool seekSet(size_t offset) { return std::fseek(file_.get(), offset, SEEK_SET) == 0; }
  bool close() {
    file_.reset();
    return true;
  }
  bool sync() {
    if (failNextSync) {
      failNextSync = false;
      return false;
    }
    return std::fflush(file_.get()) == 0;
  }
  bool truncate(size_t offset) {
    if (!sync()) return false;
    fs::resize_file(path_, offset);
    return true;
  }
  static inline bool failNextSync = false;
  static inline bool faultRead = false;
  static inline int failWriteAfter = -1;
  static inline fs::path faultDirectory;

 private:
  struct Close {
    void operator()(FILE* file) const { std::fclose(file); }
  };
  fs::path path_;
  bool directory_ = false;
  fs::directory_iterator iterator_;
  std::unique_ptr<FILE, Close> file_;
};

struct HalStorage {
  enum class PathStatus { Missing, Present, Failed };
  bool exists(const char* path) { return fs::exists(fs::path(path).relative_path()); }
  PathStatus lookupPath(const char* path) { return exists(path) ? PathStatus::Present : PathStatus::Missing; }
  HalFile open(const char* path, int flags = 0) { return {fs::path(path).relative_path(), flags ? "wb" : "rb"}; }
  HalFile openChecked(const char* path, int flags = 0) {
    if (!flags) return open(path);
    if (flags == (O_RDWR | O_CREAT | O_EXCL))
      return exists(path) ? HalFile{} : HalFile(fs::path(path).relative_path(), "w+b");
    if (flags != (O_RDWR | O_CREAT)) return {};
    return {fs::path(path).relative_path(), exists(path) ? "r+b" : "w+b"};
  }
  bool distinctClippingChains(const char* a, const char* b) {
    const auto left = fs::path(a).relative_path(), right = fs::path(b).relative_path();
    return fs::is_regular_file(left) && fs::is_regular_file(right) && !fs::equivalent(left, right);
  }
  static inline int failRenameAfter = -1;
  bool withStorageLock(bool (*fn)(void*), void* ctx) { return fn(ctx); }
  bool rename(const char* from, const char* to) {
    if (failRenameAfter == 0) {
      failRenameAfter = -1;
      return false;
    }
    if (failRenameAfter > 0) --failRenameAfter;
    std::error_code error;
    fs::rename(fs::path(from).relative_path(), fs::path(to).relative_path(), error);
    return !error;
  }
  bool openFileForRead(const char*, const std::string& path, HalFile& out) {
    out = open(path.c_str());
    return static_cast<bool>(out);
  }
  bool openFileForWrite(const char*, const std::string& path, HalFile& out) {
    out = open(path.c_str(), O_WRITE);
    return static_cast<bool>(out);
  }
  bool remove(const char* path) { return fs::remove(fs::path(path).relative_path()); }
};
inline HalStorage Storage;
