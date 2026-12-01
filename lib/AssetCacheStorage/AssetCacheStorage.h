#pragma once

#include <HalFlashPartition.h>
#include <HalMemory.h>
#include <HalStorage.h>

// CrossInk's 0x360000-byte asset image: two hyphenation banks followed by two
// UI-language slots. A compact X4 Pro keeps the same offsets on SD.
class AssetCacheStorage {
 public:
  static constexpr size_t SIZE = 0x360000;
  static constexpr const char* SD_PATH = "/.crosspoint/asset-cache.bin";
  struct Mapping : HalFlashPartition::Mapping {
    HalMemory::PsramBuffer snapshot;
  };
  class Session {
   public:
    Session(AssetCacheStorage& storage, bool edit);
    ~Session() { close(); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    explicit operator bool() const { return active; }
    bool close();

   private:
    AssetCacheStorage& storage;
    HalFile file;
    bool active = false;
  };
  bool begin();
  bool usesSd() const { return sd; }
  bool read(size_t offset, void* bytes, size_t length);
  bool write(size_t offset, const void* bytes, size_t length);
  bool erase(size_t offset, size_t length);
  bool map(size_t offset, size_t length, Mapping& mapping);

 private:
  bool provision();
  bool readInitial(size_t offset, void* bytes, size_t length);
  HalFlashPartition flash;
  HalFile* file = nullptr;
  bool sd = false;
  bool sawSdImage = false;
  bool sessionOpen = false;
  bool writable = false;
};
