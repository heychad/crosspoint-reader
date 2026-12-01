#include "AssetPackStore.h"

#include <HalMemory.h>
#include <HalStorage.h>
#include <Memory.h>
#include <mbedtls/sha256.h>
#include <strings.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>
#include <string_view>

namespace assetstore {
namespace {
using namespace assettransport;
using Reference = AssetCompanionIndex::Reference;
using Presence = HalStorage::PathStatus;
std::atomic_flag preparing = ATOMIC_FLAG_INIT;
struct Guard {
  ~Guard() { preparing.clear(); }
};
struct Digest {
  mbedtls_sha256_context hash{};
  Digest() { mbedtls_sha256_init(&hash); }
  ~Digest() { mbedtls_sha256_free(&hash); }
  bool begin() { return mbedtls_sha256_starts(&hash, 0) == 0; }
  bool add(const uint8_t* bytes, size_t n) { return mbedtls_sha256_update(&hash, bytes, n) == 0; }
  bool finish(char (&out)[65]) {
    uint8_t bytes[32];
    if (mbedtls_sha256_finish(&hash, bytes)) return false;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); ++i) {
      out[2 * i] = hex[bytes[i] >> 4];
      out[2 * i + 1] = hex[bytes[i] & 15];
    }
    out[64] = 0;
    return true;
  }
};
struct FileInfo {
  size_t size = 0;
  char digest[65] = {};
};
struct Workspace {
  Reference references[AssetCompanionIndex::MAX_REFERENCES];
  size_t count = 0, total = 0;
  uint8_t buffer[1024];
};

static_assert(sizeof(Workspace) <= 12 * 1024);
template <typename Entry>
FileInfo fileInfo(const Entry& entry) {
  FileInfo info{entry.bytes};
  std::memcpy(info.digest, entry.sha256, sizeof(info.digest));
  return info;
}

struct Scratch {
  const char* path;
  bool owned = false;
  ~Scratch() {
    if (owned) Storage.remove(path);
  }
};

// CrossInk's references may share a file across indexes. FAT folds case at every path component.
bool pathConflict(std::string_view a, std::string_view b) {
  while (!a.empty() && !b.empty()) {
    const auto i = a.find('/'), j = b.find('/');
    const auto left = a.substr(0, i), right = b.substr(0, j);
    if (left.size() != right.size() || strncasecmp(left.data(), right.data(), left.size()) != 0) return false;
    if (left != right || i == a.npos || j == b.npos) return true;
    a.remove_prefix(i + 1);
    b.remove_prefix(j + 1);
  }
  return false;
}

bool collect(const Reference& ref, void* ctx) {
  auto& w = *static_cast<Workspace*>(ctx);
  for (size_t i = 0; i < w.count; ++i) {
    const auto& old = w.references[i];
    if (!std::strcmp(old.path, ref.path)) return old.bytes == ref.bytes && !std::strcmp(old.sha256, ref.sha256);
    if (pathConflict(old.path, ref.path)) return false;
  }
  if (w.count == AssetCompanionIndex::MAX_REFERENCES || ref.bytes > AssetCompanionIndex::MAX_REFERENCED_BYTES - w.total)
    return false;
  w.total += ref.bytes;
  w.references[w.count++] = ref;
  return true;
}

Result verify(Workspace& w, const std::string& path, const FileInfo& info, Cancel cancel,
              AssetCompanionIndex::Parser* parser = nullptr) {
  auto file = Storage.openChecked(path.c_str());
  if (!file || file.isDirectory()) return Result::WriteFailed;
  Digest digest;
  if (!digest.begin()) return Result::Memory;
  Result result = file.fileSize64() == info.size ? Result::Ok : Result::Invalid;
  size_t left = info.size;
  while (result == Result::Ok && left) {
    if (cancel.requested()) {
      result = Result::Cancelled;
      break;
    }
    const size_t n = std::min(left, sizeof(w.buffer));
    if (file.read(w.buffer, n) != static_cast<int>(n) || !digest.add(w.buffer, n))
      result = Result::WriteFailed;
    else if (parser && !parser->feed(reinterpret_cast<const char*>(w.buffer), n))
      result = Result::Invalid;
    left -= n;
  }
  char actual[65];
  if (!file.close()) return Result::WriteFailed;
  if (result != Result::Ok) return result;
  return digest.finish(actual) && !std::strcmp(actual, info.digest) && (!parser || parser->finish()) ? Result::Ok
                                                                                                     : Result::Invalid;
}

template <typename Fetch>
Result stage(Workspace& w, const std::string& temp, const std::string& dest, FileInfo& info, Fetch fetch, Cancel cancel,
             AssetCompanionIndex::Parser* parser = nullptr) {
  if (cancel.requested()) return Result::Cancelled;
  const auto presence = Storage.lookupPath(dest.c_str());
  if (presence == Presence::Failed) return Result::WriteFailed;
  const bool expected = info.digest[0] != 0;
  if (presence == Presence::Present && expected) {
    const auto current = verify(w, dest, info, cancel);
    if (current != Result::Invalid) return current;
  }
  if (!Storage.ensureDirectoryExists(dest.substr(0, dest.rfind('/')).c_str())) return Result::WriteFailed;
  Scratch scratch{temp.c_str()};
  auto file = Storage.openChecked(temp.c_str(), O_RDWR | O_CREAT | O_TRUNC);
  if (!file || file.isDirectory()) return Result::WriteFailed;
  scratch.owned = true;
  struct Writer {
    HalFile& file;
    Digest hash;
    size_t size = 0;
  } writer{file, {}, 0};
  if (!writer.hash.begin()) return Result::Memory;
  const auto result = fetch(
      [](void* ctx, const uint8_t* data, size_t n) {
        auto& dst = *static_cast<Writer*>(ctx);
        if (dst.file.write(data, n) != n || !dst.hash.add(data, n)) return false;
        dst.size += n;
        return true;
      },
      &writer);
  const bool synced = result != Result::Ok || file.sync();
  const bool closed = file.close();
  if (!closed || !synced) return Result::WriteFailed;
  if (result != Result::Ok) return result;
  char actual[65];
  if (!writer.hash.finish(actual)) return Result::WriteFailed;
  if (expected && (info.size != writer.size || std::strcmp(actual, info.digest))) return Result::Invalid;
  info.size = writer.size;
  std::memcpy(info.digest, actual, sizeof(actual));
  const auto checked = verify(w, temp, info, cancel, parser);
  if (checked != Result::Ok) return checked;
  if (cancel.requested()) return Result::Cancelled;
  if (presence == Presence::Present && !expected) {
    const auto existing = verify(w, dest, info, cancel);
    if (existing != Result::Invalid) return existing;
  }
  // Only firmware-owned cache files are replaceable. An installed bank and manual SD packs are separate.
  if (!Storage.replaceFile(temp.c_str(), dest.c_str())) return Result::WriteFailed;
  scratch.owned = false;
  return Result::Ok;
}

template <size_t N>
bool hexId(const char (&value)[N]) {
  for (size_t i = 0; i < N - 1; ++i)
    if (!((value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f'))) return false;
  return !value[N - 1];
}
}  // namespace

assettransport::Result prepare(const AssetCatalog::Selection& selected, std::string& completedPath, Cancel cancel) {
  const auto& entry = selected.entry;
  if (!hexId(selected.revision) || !hexId(entry.sha256) || !entry.bytes ||
      entry.bytes > AssetCatalog::MAX_ASSET_BYTES || !std::memchr(entry.code, 0, sizeof(entry.code)))
    return Result::Invalid;
  if (preparing.test_and_set()) return Result::WriteFailed;
  Guard guard;
  auto memory = HalMemory::allocatePsram(sizeof(Workspace));
  if (!memory) return Result::Memory;
  auto& w = *::new (memory.get()) Workspace{};
  const auto root = std::string("/.crosspoint/asset-downloads/") + entry.sha256 + "/" + selected.revision + "/";
  const auto temp = root + "incoming.tmp";
  FileInfo indexes[2]{};
  constexpr const char* indexNames[] = {"notices.json", "sources.json"};
  for (size_t i = 0; i < 2; ++i) {
    const auto index = i == 0 ? Index::Notices : Index::Sources;
    const AssetCompanionIndex::Options options{selected.kind, entry.code, selected.revision, collect, &w};
    auto parser = makeUniqueNoThrow<AssetCompanionIndex::Parser>(options);
    if (!parser) return Result::Memory;
    if (parser->error()) return Result::Invalid;
    auto& info = indexes[i];
    const auto dest = root + indexNames[i];
    const auto result = stage(
        w, temp, dest, info, [&](Sink sink, void* ctx) { return fetchIndex(selected, index, sink, ctx, cancel); },
        cancel, parser.get());
    if (result != Result::Ok) return result;
  }
  auto sourcePath = [&](const Reference& ref) {
    // The parser checked the snapshots/<revision>/ prefix of every reference.
    return root + (ref.path + sizeof("snapshots/") - 1 + sizeof(selected.revision));
  };
  for (size_t i = 0; i < w.count; ++i) {
    const auto& ref = w.references[i];
    auto info = fileInfo(ref);
    const auto result = stage(
        w, temp, sourcePath(ref), info,
        [&](Sink sink, void* ctx) { return fetchSource(selected, ref, sink, ctx, cancel); }, cancel);
    if (result != Result::Ok) return result;
  }
  // The companion parser validated the code before it can become a filename.
  const std::string name = selected.kind == AssetCatalog::Kind::Translation
                               ? std::string(entry.code) + ".yaml"
                               : std::string("hyph-") + entry.code + ".cphyph";
  auto info = fileInfo(entry);
  const auto path = root + name;
  const auto result = stage(
      w, temp, path, info, [&](Sink sink, void* ctx) { return fetchPayload(selected, sink, ctx, cancel); }, cancel);
  if (result != Result::Ok) return result;
  for (size_t i = 0; i < 2; ++i) {
    const auto checked = verify(w, root + indexNames[i], indexes[i], cancel);
    if (checked != Result::Ok) return checked;
  }
  for (size_t i = 0; i < w.count; ++i) {
    const auto& ref = w.references[i];
    const auto checked = verify(w, sourcePath(ref), fileInfo(ref), cancel);
    if (checked != Result::Ok) return checked;
  }
  const auto checked = verify(w, path, info, cancel);
  if (checked == Result::Ok) completedPath = path;
  return checked;
}
}  // namespace assetstore
