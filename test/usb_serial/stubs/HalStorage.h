#pragma once
#include <array>
#include <cstring>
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
  unsigned generation = 1;
  bool fail = false;
  std::vector<std::array<uint8_t, 32>> records;
  std::string opened;
  enum class PathStatus { Missing, Present, Failed };
  bool created = false;
  PathStatus lookupPath(const char* path) const {
    if (fail) return PathStatus::Failed;
    return std::string(path) == "/AUTHORS" && !created ? PathStatus::Missing : PathStatus::Present;
  }
  bool mkdir(const char* path, bool parents) {
    created = parents && std::string(path) == "/AUTHORS";
    return created;
  }
  struct File {
    bool exists, directory;
    std::string name;
    size_t getName(char* buffer, size_t size) const {
      if (name.size() >= size) return 0;
      memcpy(buffer, name.c_str(), name.size() + 1);
      return name.size();
    }
    explicit operator bool() const { return exists; }
    bool isDirectory() const { return directory; }
    bool close() const { return true; }
  };
  File openChecked(const char* path) {
    opened = path;
    return {opened != "/missing", opened != "/book.epub", opened.substr(opened.rfind('/') + 1)};
  }
  bool beginMutationSnapshot(MutationSnapshot& s) const {
    s = generation;
    return true;
  }
  bool mutationSnapshotUnchanged(MutationSnapshot s) const { return s == generation; }
  SnapshotFormat snapshotFormat(MutationSnapshot) const { return SnapshotFormat::Fat; }
  SnapshotRead readDirectoryRecordAtPath(const char*, MutationSnapshot s, DirectoryCursor& c, uint8_t* record) {
    if (fail) return SnapshotRead::Failed;
    if (s != generation) return SnapshotRead::Changed;
    if (c.pos == records.size()) return SnapshotRead::End;
    std::memcpy(record, records[c.pos++].data(), 32);
    return SnapshotRead::Record;
  }
};
inline HalStorage Storage;
