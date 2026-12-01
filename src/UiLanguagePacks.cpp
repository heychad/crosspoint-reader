#include "UiLanguagePacks.h"

#include <AssetCacheStorage.h>
#include <I18n.h>
#include <I18nPackSchema.h>
#include <Memory.h>

#include <cstring>

namespace uilanguagepacks {
using namespace language_cache;
namespace {
AssetCacheStorage storage;
AssetCacheStorage::Mapping active;
Installed pinned;
std::unique_ptr<uint16_t[]> offsets;
bool prepared = false;
bool readError = false;

void release(AssetCacheStorage::Mapping& map) {
  if (!map.snapshot) HalFlashPartition::unmap(map);
  map = {};
}

Input inputFor(HalFile& file) {
  return {&file, [](void* ctx, void* data, size_t n) { return static_cast<HalFile*>(ctx)->read(data, n); },
          [](void* ctx) { return static_cast<HalFile*>(ctx)->seek(0); }};
}

bool mapSlot(int slot, AssetCacheStorage::Mapping& map) {
  return storage.map(slotOffset(AssetCacheStorage::SIZE, slot), SLOT_SIZE, map);
}

bool samePinnedSlot() {
  AssetCacheStorage::Mapping map;
  if (!mapSlot(pinned.slot, map)) return false;
  Installed current;
  const bool same = open(map.data, map.size, i18n_packs::schema, current) && current.generation == pinned.generation &&
                    current.checksum == pinned.checksum && !std::strcmp(current.metadata.code, pinned.metadata.code);
  release(map);
  return same;
}
}  // namespace

void begin(const char* code, uint64_t generation) {
  if (!code || !generation || active.data) return;
  if (!storage.begin()) {
    readError = true;
    return;
  }
  AssetCacheStorage::Session session(storage, false);
  if (!session) {
    readError = true;
    return;
  }
  for (int i = 0; i < 2; ++i) {
    AssetCacheStorage::Mapping map;
    if (!mapSlot(i, map)) {
      readError = true;
      continue;
    }
    Installed info;
    if (!open(map.data, map.size, i18n_packs::schema, info) || std::strcmp(code, info.metadata.code) ||
        generation != info.generation) {
      release(map);
      continue;
    }
    offsets = makeUniqueNoThrow<uint16_t[]>(i18n_packs::schema.count);
    if (!offsets || !open(map.data, map.size, i18n_packs::schema, info, offsets.get()) || !session.close()) {
      release(map);
      readError = true;
      return;
    }
    pinned = info;
    pinned.slot = i;
    active = std::move(map);
    I18N.setPack(I18n::languageFromCode(info.metadata.keyboard), active.data, offsets.get());
    return;
  }
  if (!session.close()) readError = true;
}

const Metadata* mounted() { return active.data ? &pinned.metadata : nullptr; }

Result inspectFile(const char* path, Metadata& metadata) {
  if (prepared) return Result::RestartRequired;
  auto file = Storage.open(path, O_RDONLY);
  if (!file || file.isDirectory()) return Result::Io;
  if (file.fileSize64() > MAX_SOURCE_SIZE) return Result::TooLarge;
  const Result result = inspect(inputFor(file), metadata);
  return file.close() ? result : Result::Io;
}

Result installFile(const char* path, const char* confirmedCode, Installed& installed) {
  if (prepared) return Result::RestartRequired;
  if (readError) return Result::StorageUnavailable;
  if (!confirmedCode || !validCode(confirmedCode)) return Result::Invalid;
  auto file = Storage.open(path, O_RDONLY);
  if (!file || file.isDirectory()) return Result::Io;
  if (file.fileSize64() > MAX_SOURCE_SIZE) return Result::TooLarge;
  const Input source = inputFor(file);
  Metadata metadata;
  ValidationOptions options{};
  options.expectedCode = confirmedCode;
  const Result valid = validate(source, i18n_packs::schema, metadata, options);
  if (valid != Result::Ok) return valid;
  if (!source.rewind(source.context)) return Result::Io;
  if (!storage.begin()) return Result::StorageUnavailable;
  auto staging = HalMemory::allocatePsram(SLOT_SIZE);
  if (!staging && storage.usesSd()) return Result::Memory;
  AssetCacheStorage::Session session(storage, true);
  if (!session || (storage.usesSd() && pinned.slot >= 0 && !samePinnedSlot())) return Result::StorageUnavailable;
  Flash flash{
      &storage, AssetCacheStorage::SIZE,
      [](void* ctx, size_t o, void* data, size_t n) { return static_cast<AssetCacheStorage*>(ctx)->read(o, data, n); },
      [](void* ctx, size_t o, const void* data, size_t n) {
        return static_cast<AssetCacheStorage*>(ctx)->write(o, data, n);
      },
      [](void* ctx, size_t o, size_t n) { return static_cast<AssetCacheStorage*>(ctx)->erase(o, n); }};
  const Result result = install(source, i18n_packs::schema, flash, pinned.slot, installed, staging.get());
  prepared = result == Result::Ok;
  const bool closed = session.close();
  if (!file.close() || !closed) return Result::Io;
  if ((result == Result::Ok || result == Result::Unchanged) && std::strcmp(installed.metadata.code, confirmedCode))
    return Result::Invalid;
  return result;
}
}  // namespace uilanguagepacks
