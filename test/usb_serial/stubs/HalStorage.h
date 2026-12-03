#pragma once
#include <fcntl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>
class HalStorage {
 public:
  enum class SnapshotFormat { Unknown, Fat, ExFat };
  enum class SnapshotRead { Record, End, Changed, Failed };
  struct DirectoryCursor {
    size_t pos = 0;
  };
  using MutationSnapshot = unsigned;
  using MutationMarker = unsigned;
  bool captureMutationMarker(unsigned& value) const {
    value = generation;
    return healthy;
  }
  bool mutationMarkerUnchanged(unsigned value) const { return healthy && value == generation; }
  std::map<std::string, uint32_t> clusters;
  uint32_t nextCluster = 2;
  std::string failRenameSource, failRemovePath;
  bool blockRecoveryRename = false;
  unsigned generation = 1;
  bool fail = false, readFails = false, shortRead = false;
  size_t failedSeek = SIZE_MAX;
  std::vector<std::array<uint8_t, 32>> records;
  std::map<std::string, std::vector<std::array<uint8_t, 32>>> directories;
  std::string opened;
  enum class PathStatus { Missing, Present, Failed };
  bool created = false, healthy = true, syncFails = false, closeFails = false, renameFails = false, corruptRead = false;
  std::map<std::string, std::string> files;
  bool distinctMoveChains(const char* a, const char* b) { return clusters.at(a) != clusters.at(b); }
  bool settingsSingleClusterEligible(const char* path) const {
    const auto entry = files.find(path);
    return entry != files.end() && !entry->second.empty() && entry->second.size() <= 512;
  }
  bool observedSdmmcHealthy() const { return healthy; }
  bool ensureDirectoryExists(const char*) const { return !fail; }
  bool withStorageLock(bool (*operation)(void*), void* context) { return operation(context); }
  bool remove(const char* path) {
    ++generation;
    if (failRemovePath == path) return false;
    clusters.erase(path);
    return files.erase(path) != 0;
  }
  bool rename(const char* from, const char* to) {
    if (renameFails || failRenameSource == from ||
        (blockRecoveryRename && std::string(from).ends_with("/USBRPL.OLD")) || !files.count(from) || files.count(to))
      return false;
    clusters[to] = clusters[from];
    clusters.erase(from);
    files.emplace(to, std::move(files.at(from)));
    files.erase(from);
    ++generation;
    return true;
  }
  PathStatus lookupPath(const char* path) const {
    if (fail) return PathStatus::Failed;
    if (std::string(path).starts_with("/Library/") || std::string(path).starts_with("/FoNtS/") ||
        std::string(path).starts_with("/zDev/") || std::string(path).starts_with("/.crosspoint/usb-") ||
        std::string(path).starts_with("/.crosspoint/epub_") || std::string(path).starts_with("/.crosspoint/USBRPL."))
      return files.count(path) ? PathStatus::Present : PathStatus::Missing;
    return std::string(path) == "/AUTHORS" && !created ? PathStatus::Missing : PathStatus::Present;
  }
  bool mkdir(const char* path, bool parents) {
    created = parents && std::string(path) == "/AUTHORS";
    return created;
  }
  struct File {
    bool exists = false, directory = false;
    std::string name;
    size_t getName(char* buffer, size_t size) const {
      const auto leaf = name.substr(name.rfind('/') + 1);
      if (leaf.size() >= size) return 0;
      memcpy(buffer, leaf.c_str(), leaf.size() + 1);
      return leaf.size();
    }
    explicit operator bool() const { return exists; }
    bool isDirectory() const { return directory; }
    HalStorage* storage = nullptr;
    std::string* bytes = nullptr;
    size_t pos = 0;
    bool close() const { return !storage || !storage->closeFails; }
    size_t fileSize64() const { return bytes->size(); }
    uint32_t firstCluster() const { return bytes->empty() ? 0 : storage->clusters.at(name); }
    bool sync() const { return !storage->syncFails; }
    bool isUnallocatedEmpty() const { return bytes && bytes->empty(); }
    bool hasError() const { return false; }
    bool seekSet(size_t offset) { return offset != storage->failedSeek && seek(offset); }
    bool seek(size_t offset) {
      pos = offset;
      return offset <= bytes->size();
    }
    int read(void* out, size_t n) {
      if (storage->readFails) return -1;
      n = std::min(n, bytes->size() - pos);
      if (storage->shortRead && n) --n;
      memcpy(out, bytes->data() + pos, n);
      if (storage->corruptRead && n) static_cast<uint8_t*>(out)[0] ^= 1;
      pos += n;
      return int(n);
    }
    size_t write(const uint8_t* input, size_t n) {
      bytes->append(reinterpret_cast<const char*>(input), n);
      ++storage->generation;
      return n;
    }
  };
  File openChecked(const char* path, int flags = O_RDONLY) {
    opened = path;
    if ((flags & O_EXCL) && files.count(path)) return {};
    if (flags & O_CREAT) files.try_emplace(path);
    if (std::string(path).starts_with("/.crosspoint/epub_") && !files.count(path)) return {};
    if (files.count(path)) {
      if (flags & O_TRUNC) {
        files[path].clear();
        clusters[path] = nextCluster++;
      }
      if (!clusters[path]) clusters[path] = nextCluster++;
      return {true, false, path, this, &files.at(path)};
    }
    return {opened != "/missing", opened != "/book.epub", opened.substr(opened.rfind('/') + 1)};
  }
  bool beginMutationSnapshot(MutationSnapshot& s) const {
    s = generation;
    return true;
  }
  bool mutationSnapshotUnchanged(MutationSnapshot s) const { return s == generation; }
  SnapshotFormat snapshotFormat(MutationSnapshot) const { return SnapshotFormat::Fat; }
  SnapshotRead readDirectoryRecordAtPath(const char* path, MutationSnapshot s, DirectoryCursor& c, uint8_t* record) {
    if (fail) return SnapshotRead::Failed;
    if (s != generation) return SnapshotRead::Changed;
    auto it = directories.find(path);
    if (!directories.empty() && it == directories.end()) return SnapshotRead::Failed;
    auto& entries = directories.empty() ? records : it->second;
    if (c.pos == entries.size()) return SnapshotRead::End;
    std::memcpy(record, entries[c.pos++].data(), 32);
    return SnapshotRead::Record;
  }
};
using HalFile = HalStorage::File;
inline HalStorage Storage;
