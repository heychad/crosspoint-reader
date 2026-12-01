#include "AssetCacheStorage.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#ifndef SIMULATOR
#include <Arduino.h>
#endif

namespace {
bool contains(size_t offset, size_t length) {
  return offset <= AssetCacheStorage::SIZE && length <= AssetCacheStorage::SIZE - offset;
}
}  // namespace

bool AssetCacheStorage::begin() {
  if (flash.begin(false)) {
    if (flash.size() == SIZE) return true;
    if (flash.size() > SIZE) return false;
  } else if (!flash.incompatibleLayout()) {
    return false;
  }
  sd = HalMemory::getPsramHeap().totalBytes != 0;
  return sd;
}

// Project compact flash banks and language slots into their CrossInk SD image
// positions. Before installation this is a read-only view of the old layout.
bool AssetCacheStorage::readInitial(size_t offset, void* bytes, size_t length) {
  auto* out = static_cast<uint8_t*>(bytes);
  std::memset(out, 0xff, length);
  if (!flash.size()) return true;
  constexpr size_t slots = 2 * 65536;
  constexpr size_t bank = (SIZE - slots) / 2;
  const size_t oldBank = (flash.size() - slots) / 2;
  const auto copy = [&](size_t start, size_t oldStart, size_t count) {
    const size_t first = std::max(offset, start);
    const size_t last = std::min(offset + length, start + count);
    return first >= last || flash.read(oldStart + first - start, out + (first - offset), last - first);
  };
  return copy(0, 0, oldBank) && copy(bank, oldBank, oldBank) && copy(2 * bank, 2 * oldBank, slots);
}

bool AssetCacheStorage::provision() {
  // The UI language slots and dictionary banks share this upstream staging path.
  static std::mutex provisionLock;
  std::lock_guard<std::mutex> guard(provisionLock);
  const auto status = Storage.lookupPath(SD_PATH);
  if (status != HalStorage::PathStatus::Missing) return status == HalStorage::PathStatus::Present;
  if (!Storage.ensureDirectoryExists("/.crosspoint")) return false;
  constexpr char staging[] = "/.crosspoint/asset-cache.bin.tmp";
  auto output = Storage.open(staging, O_RDWR | O_CREAT | O_TRUNC);
  if (!output) return false;
  uint8_t chunk[512];
  bool ok = true;
  for (size_t offset = 0; ok && offset < SIZE; offset += sizeof(chunk)) {
    ok = readInitial(offset, chunk, sizeof(chunk)) && output.write(chunk, sizeof(chunk)) == sizeof(chunk);
#ifndef SIMULATOR
    if (offset % 16384 == 0) delay(1);
#endif
  }
  // Verify the staged copy before publishing it, including the inactive bank
  // and both language slots that the dictionary reader will never validate.
  ok = ok && output.sync() && output.seek(0);
  uint8_t actual[sizeof(chunk)];
  for (size_t offset = 0; ok && offset < SIZE; offset += sizeof(chunk)) {
    ok = readInitial(offset, chunk, sizeof(chunk)) && output.read(actual, sizeof(actual)) == sizeof(actual) &&
         !std::memcmp(chunk, actual, sizeof(chunk));
#ifndef SIMULATOR
    if (offset % 16384 == 0) delay(1);
#endif
  }
  ok = output.close() && ok;
  if (ok && Storage.lookupPath(SD_PATH) == HalStorage::PathStatus::Missing && Storage.rename(staging, SD_PATH))
    return true;
  Storage.remove(staging);
  return false;
}

AssetCacheStorage::Session::Session(AssetCacheStorage& storage, bool edit) : storage(storage) {
  if (storage.sessionOpen) return;
  if (storage.sd) {
    const auto status = Storage.lookupPath(SD_PATH);
    if (status == HalStorage::PathStatus::Failed || (storage.sawSdImage && status == HalStorage::PathStatus::Missing))
      return;
    if (status == HalStorage::PathStatus::Present || edit) {
      if (status == HalStorage::PathStatus::Missing && !storage.provision()) return;
      file = Storage.open(SD_PATH, edit ? O_RDWR : O_RDONLY);
      if (!file || file.isDirectory() || file.fileSize64() != SIZE) return;
      storage.sawSdImage = true;
      storage.file = &file;
    }
  } else if (edit && !storage.flash.begin(true)) {
    return;
  }
  storage.writable = edit;
  storage.sessionOpen = active = true;
}
bool AssetCacheStorage::Session::close() {
  if (!active) return true;
  active = storage.sessionOpen = storage.writable = false;
  const bool opened = storage.file != nullptr;
  storage.file = nullptr;
  return !opened || file.close();
}

bool AssetCacheStorage::read(size_t offset, void* bytes, size_t length) {
  if (!sessionOpen || !contains(offset, length)) return false;
  if (!sd) return flash.read(offset, bytes, length);
  if (!file) return readInitial(offset, bytes, length);
  return (file->position() == offset || file->seek(offset)) && file->read(bytes, length) == static_cast<int>(length);
}
bool AssetCacheStorage::write(size_t offset, const void* bytes, size_t length) {
  if (!writable || !contains(offset, length)) return false;
  if (!sd) return flash.write(offset, bytes, length);
  return file && file->seek(offset) && file->write(static_cast<const uint8_t*>(bytes), length) == length &&
         file->sync();
}

bool AssetCacheStorage::erase(size_t offset, size_t length) {
  if (!writable || !contains(offset, length) || offset % 4096 || length % 4096) return false;
  if (!sd) return flash.erase(offset, length);
  if (!file || !file->seek(offset)) return false;
  uint8_t erased[512];
  std::memset(erased, 0xff, sizeof(erased));
  for (size_t done = 0; done < length; done += sizeof(erased))
    if (file->write(erased, sizeof(erased)) != sizeof(erased)) return false;
  return file->sync();
}

bool AssetCacheStorage::map(size_t offset, size_t length, Mapping& mapping) {
  if (!sessionOpen || mapping.data || !length || !contains(offset, length)) return false;
  if (!sd) return flash.map(offset, length, mapping);
  auto snapshot = HalMemory::allocatePsram(length);
  if (!snapshot) return false;
  for (size_t done = 0; done < length; done += 4096)
    if (!read(offset + done, snapshot.get() + done, std::min<size_t>(4096, length - done))) return false;
  mapping.snapshot = std::move(snapshot);
  mapping.data = mapping.snapshot.get();
  mapping.size = length;
  return true;
}
