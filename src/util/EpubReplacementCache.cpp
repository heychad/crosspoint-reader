#include "EpubReplacementCache.h"

#include <HalStorage.h>
#include <Memory.h>
#include <strings.h>

#include <cstring>
#include <string_view>

#include "network/sync/PathDirectoryScan.h"

namespace epubcache {
namespace {
enum class Kind { Keep, File, Directory };

bool same(std::string_view a, std::string_view b) {
  return a.size() == b.size() && strncasecmp(a.data(), b.data(), a.size()) == 0;
}
bool number(std::string_view value) {
  return !value.empty() && value.size() <= 10 && value.find_first_not_of("0123456789") == value.npos;
}

Kind derived(std::string_view name) {
  if (same(name, "html") || same(name, "sections")) return Kind::Directory;
  for (auto path : {"book.bin", "spine.bin.tmp", "toc.bin.tmp", ".items.bin", "css_rules.cache", "css_rules.cache.tmp",
                    "css_rules.cache.bak", ".tmp.css", ".cover.gif", ".cover.jpg", ".cover.png"}) {
    if (same(name, path)) return Kind::File;
  }
  if (name.size() > 4 && same(name.substr(name.size() - 4), ".tmp")) name.remove_suffix(4);
  const auto dot = name.rfind('.');
  if (dot == name.npos) return Kind::Keep;
  const auto base = name.substr(0, dot), ext = name.substr(dot);
  if (same(ext, ".bmp")) {
    if (same(base, "cover") || same(base, "cover_crop") || same(base, "cover_original") ||
        same(base, "cover_original_crop") || same(base, "cover_legacy_v2") || same(base, "cover_legacy_v2_crop"))
      return Kind::File;
    if (same(base.substr(0, 6), "thumb_") && number(base.substr(6))) return Kind::File;
  }
  if (!same(base.substr(0, 4), "img_")) return Kind::Keep;
  const auto delim = base.find('_', 4);
  if (delim == base.npos || !number(base.substr(4, delim - 4)) || !number(base.substr(delim + 1))) return Kind::Keep;
  for (auto format : {".jpeg", ".jpg", ".png", ".gif", ".pxc"})
    if (same(ext, format)) return Kind::File;
  return Kind::Keep;
}

struct Batch {
  struct Entry {
    char name[64];
    bool directory;
  };
  Entry entries[16];
  size_t count = 0;
  const std::string& path;
  HalStorage::MutationSnapshot snapshot{};
  explicit Batch(const std::string& path) : path(path) {}
  static bool remove(void* context) {
    const auto& batch = *static_cast<Batch*>(context);
    if (!Storage.mutationSnapshotUnchanged(batch.snapshot)) return false;
    for (size_t i = 0; i < batch.count; ++i) {
      const auto& entry = batch.entries[i];
      const auto path = batch.path + "/" + entry.name;
      if (!(entry.directory ? Storage.removeDir(path.c_str()) : Storage.remove(path.c_str()))) return false;
    }
    return true;
  }
  static bool collect(void* context, const wirecheck::DirectoryEntry& entry) {
    auto& batch = *static_cast<Batch*>(context);
    const auto kind = derived(entry.name);
    if (kind == Kind::Keep) return true;
    if (entry.directory != (kind == Kind::Directory) || strlen(entry.name) >= sizeof(Entry::name)) return false;
    auto& selected = batch.entries[batch.count++];
    strcpy(selected.name, entry.name);
    selected.directory = entry.directory;
    return true;
  }
};
}  // namespace

bool clearDerived(const std::string& cachePath) {
  const auto presence = Storage.lookupPath(cachePath.c_str());
  if (presence == HalStorage::PathStatus::Missing) return true;
  if (presence != HalStorage::PathStatus::Present) return false;
  auto batch = makeUniqueNoThrow<Batch>(cachePath);
  if (!batch) return false;
  while (true) {
    if (!Storage.beginMutationSnapshot(batch->snapshot)) return false;
    batch->count = 0;
    const wirecheck::PathDirectoryScan::Callbacks callbacks{batch.get(), [](void*) { return true; }, Batch::collect};
    auto scan = makeUniqueNoThrow<wirecheck::PathDirectoryScan>(Storage, batch->snapshot, cachePath.c_str(), callbacks);
    if (!scan) return false;
    auto result = wirecheck::ScanResult::Pending;
    while (result == wirecheck::ScanResult::Pending && batch->count < 16) result = scan->step();
    scan.reset();
    if (result == wirecheck::ScanResult::Failed || !Storage.withStorageLock(Batch::remove, batch.get())) return false;
    if (!batch->count) return true;
  }
}
}  // namespace epubcache
