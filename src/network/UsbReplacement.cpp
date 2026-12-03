#include "UsbReplacement.h"

#include <CheckedStoragePath.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <StoredPathSpelling.h>
#include <esp_rom_crc.h>
#include <strings.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

#include "ProtectedPaths.h"
#include "SdCardFontSystem.h"
#include "UsbSerialPath.h"
#include "util/BookCacheUtils.h"
#ifdef ARDUINO
#include <Arduino.h>

#include "util/TaskWatchdog.h"
#endif

namespace usbserial::replacement {
namespace {
using Presence = HalStorage::PathStatus;
constexpr auto stage = protectedpaths::USB_UPLOAD_STAGE;
constexpr char previous[] = "/.crosspoint/USBRPL.OLD";
constexpr char intent[] = "/.crosspoint/USBRPL.ACT";
constexpr char retiring[] = "/.crosspoint/USBRPL.DEL";
constexpr char draft[] = "/.crosspoint/USBRPL.JRN";
constexpr size_t pathOffset = 32, maxPath = 255;
using Record = std::array<uint8_t, pathOffset + maxPath + 4>;

bool validPath(std::string_view path) {
  if (path.size() < 6 || path.size() > maxPath || path.front() != '/' ||
      strncasecmp(path.data() + path.size() - 5, ".epub", 5))
    return false;
  path.remove_prefix(1);
  while (!path.empty()) {
    const auto separator = path.find('/');
    const auto component = path.substr(0, separator);
    if (component.empty() || component.front() == '.' || !checkedStorageComponentUnits(component)) return false;
    if (separator == path.npos) return true;
    path.remove_prefix(separator + 1);
  }
  return false;
}

void put(uint8_t* data, uint64_t value, unsigned bytes) {
  for (unsigned i = 0; i < bytes; ++i) data[i] = static_cast<uint8_t>(value >> (8 * i));
}
uint64_t get(const uint8_t* data, unsigned bytes) {
  uint64_t value = 0;
  for (unsigned i = 0; i < bytes; ++i) value |= uint64_t(data[i]) << (8 * i);
  return value;
}

bool readRecord(const char* path, Record& data, size_t& size) {
  auto file = Storage.openChecked(path);
  if (!file || file.isDirectory()) return false;
  const auto n = file.fileSize64();
  if (n <= pathOffset + 4 || n > data.size()) return false;
  size = size_t(n);
  return file.read(data.data(), size) == int(size) && !file.hasError() && file.close() &&
         (!memcmp(data.data(), "URP1", 4) || !memcmp(data.data(), "URP2", 4) || !memcmp(data.data(), "UCR1", 4)) &&
         get(data.data() + size - 4, 4) == esp_rom_crc32_le(0, data.data(), size - 4);
}

bool createMarker(const char* path) {
  auto file = Storage.openChecked(path, O_CREAT | O_EXCL | O_WRONLY);
  return file && file.sync() && file.close() && Storage.observedSdmmcHealthy();
}

bool seal(const std::string& dest, const FileId* old, const FileId& next, uint32_t crc) {
  Record data{}, check{};
  memcpy(data.data(), old ? "URP2" : "UCR1", 4);
  if (old) {
    put(data.data() + 4, old->bytes, 8);
    put(data.data() + 12, old->cluster, 4);
  }
  put(data.data() + 16, next.bytes, 8);
  put(data.data() + 24, next.cluster, 4);
  put(data.data() + 28, crc, 4);
  memcpy(data.data() + pathOffset, dest.data(), dest.size());
  const size_t end = pathOffset + dest.size();
  put(data.data() + end, esp_rom_crc32_le(0, data.data(), end), 4);
  auto file = Storage.openChecked(draft, O_RDWR | O_CREAT | O_TRUNC);
  if (!file || file.isDirectory() || file.write(data.data(), end + 4) != end + 4 || !file.sync() || file.hasError() ||
      !file.close())
    return false;
  size_t size = 0;
  if (!readRecord(draft, check, size) || size != end + 4 || data != check || !Storage.observedSdmmcHealthy())
    return false;
  // The closed journal is immutable while this separate, allocation-free marker exists.
  return createMarker(intent);
}

bool identify(const char* path, FileId& id) {
  auto file = Storage.openChecked(path);
  if (!file || file.isDirectory()) return false;
  id = {file.fileSize64(), file.firstCluster()};
  return (!id.bytes || id.cluster >= 2) && !file.hasError() && file.close();
}

bool matches(const char* path, const FileId& expected) {
  FileId actual;
  return identify(path, actual) && actual == expected;
}

bool verifyCrc(const char* path, uint64_t bytes, uint32_t expected) {
  auto file = Storage.openChecked(path);
  if (!file || file.isDirectory() || file.fileSize64() != bytes) return false;
  uint8_t buf[1024];
  uint32_t crc = 0;
  while (bytes) {
    const size_t n = std::min<uint64_t>(bytes, sizeof(buf));
    if (file.read(buf, n) != int(n)) return false;
    crc = esp_rom_crc32_le(crc, buf, n);
    bytes -= n;
#ifdef ARDUINO
    resetTaskWatchdogIfSubscribed();
    yield();
#endif
  }
  return crc == expected && !file.hasError() && file.close() && Storage.observedSdmmcHealthy();
}

bool finishNew(const std::string& dest) {
  constexpr std::string_view fonts = SdCardFontRegistry::FONTS_DIR_VISIBLE;
  if (dest.size() > fonts.size() && dest[fonts.size()] == '/' && !strncasecmp(dest.c_str(), fonts.data(), fonts.size()))
    sdFontSystem.markRegistryDirty();
  return Storage.remove(intent);
}

bool recoverLocked(void*) {
  const auto marker = Storage.lookupPath(intent), backup = Storage.lookupPath(previous);
  const auto retirement = Storage.lookupPath(retiring);
  if (retirement == Presence::Failed) return false;
  if (marker == Presence::Missing) return backup == Presence::Missing && retirement == Presence::Missing;
  FileId markerFile;
  if (marker != Presence::Present || backup == Presence::Failed || !identify(intent, markerFile) || markerFile.bytes)
    return false;
  if (retirement == Presence::Present && (!identify(retiring, markerFile) || markerFile.bytes)) return false;
  Record data{};
  size_t size = 0;
  if (!readRecord(draft, data, size)) return false;
  const std::string dest(reinterpret_cast<const char*>(data.data() + pathOffset), size - pathOffset - 4);
  const bool creating = !memcmp(data.data(), "UCR1", 4);
  if (creating ? !publicUploadPath(dest)
               : (!validPath(dest) || protectedpaths::isSensitivePath(dest.c_str(), protectedpaths::PathAccess::Write)))
    return false;
  const FileId old{get(data.data() + 4, 8), uint32_t(get(data.data() + 12, 4))};
  const FileId next{get(data.data() + 16, 8), uint32_t(get(data.data() + 24, 4))};
  const char* recordedStage = !memcmp(data.data(), "URP1", 4) ? protectedpaths::LEGACY_USB_UPLOAD_STAGE : stage;
  const auto current = Storage.lookupPath(dest.c_str()), staged = Storage.lookupPath(recordedStage);
  if (current == Presence::Failed || staged == Presence::Failed || (old.cluster && old.cluster == next.cluster))
    return false;
  if (staged == Presence::Present && !matches(recordedStage, next)) return false;

  if (creating) {
    if (backup != Presence::Missing || retirement != Presence::Missing || old != FileId{} || next.bytes > UINT32_MAX)
      return false;
    const auto slash = dest.rfind('/');
    auto parent = dest.substr(0, slash);
    if (slash && (!resolveStoredPathSpelling(parent, true) || dest.compare(0, slash, parent) != 0)) return false;
    const auto crc = uint32_t(get(data.data() + 28, 4));
    // Publication dirtied the library before sealing the intent. Reapply it only after resolving the names.
    if (staged == Presence::Present) {
      // Two directory entries may name the same FAT chain after a power cut. Keep both until explicitly repaired.
      if (current != Presence::Missing || !verifyCrc(recordedStage, next.bytes, crc) ||
          !Storage.rename(recordedStage, dest.c_str()))
        return false;
    }
    return Storage.lookupPath(recordedStage) == Presence::Missing && matches(dest.c_str(), next) &&
           verifyCrc(dest.c_str(), next.bytes, crc) &&
           (!library::isLibraryBookFile(dest) || library::markLibraryIndexDirty()) && finishNew(dest);
  }

  if (backup == Presence::Present) {
    // SdFat can free the allocation before it removes the name. Never retry that free after a reset.
    if (retirement != Presence::Missing) return false;
    if (!matches(previous, old)) {
      // Rename creates an empty private entry before linking it to the book.
      if (!old.bytes || current != Presence::Present || staged != Presence::Present || !matches(dest.c_str(), old) ||
          !matches(previous, FileId{0, 0}) || !Storage.remove(previous))
        return false;
      return Storage.observedSdmmcHealthy() && Storage.remove(intent);
    }
    if (current == Presence::Missing) {
      if (!Storage.rename(previous, dest.c_str()) || !matches(dest.c_str(), old) ||
          Storage.lookupPath(previous) != Presence::Missing)
        return false;
    } else {
      // Both names present after a torn rename can refer to the same FAT allocation.
      if (staged != Presence::Missing || !matches(dest.c_str(), next) ||
          !verifyCrc(dest.c_str(), next.bytes, uint32_t(get(data.data() + 28, 4))) || !createMarker(retiring) ||
          !Storage.remove(previous))
        return false;
    }
  } else if (current != Presence::Present ||
             (!matches(dest.c_str(), old) &&
              (staged != Presence::Missing || !matches(dest.c_str(), next) ||
               !verifyCrc(dest.c_str(), next.bytes, uint32_t(get(data.data() + 28, 4)))))) {
    return false;
  }
  // Keep a leftover stage until the next upload. Its presence disambiguates a restored old file if rebooted here.
  const auto cleanup = Storage.lookupPath(retiring);
  return Storage.observedSdmmcHealthy() &&
         (cleanup == Presence::Missing || (cleanup == Presence::Present && Storage.remove(retiring))) &&
         Storage.remove(intent);
}
}  // namespace

bool resolveExisting(std::string& path, FileId& id) {
  if (!validPath(path)) return false;
  if (!resolveStoredPathSpelling(path, false)) return false;
  return validPath(path) && !protectedpaths::isSensitivePath(path.c_str(), protectedpaths::PathAccess::Write) &&
         identify(path.c_str(), id);
}

bool recover() { return Storage.withStorageLock(recoverLocked, nullptr); }

bool journalClear() {
  for (const auto* path : {intent, previous, retiring}) {
    if (Storage.lookupPath(path) != Presence::Missing) return false;
  }
  return true;
}

bool publishNew(const std::string& path, uint32_t bytes, uint32_t crc, bool& ownsStage) {
  FileId next;
  if (!publicUploadPath(path) || Storage.lookupPath(path.c_str()) != Presence::Missing || !identify(stage, next) ||
      next.bytes != bytes || !recoverLocked(nullptr))
    return false;
  if (library::isLibraryBookFile(path) && !library::markLibraryIndexDirty()) return false;
  ownsStage = false;
  if (!seal(path, nullptr, next, crc) || !Storage.rename(stage, path.c_str())) return false;
  return Storage.lookupPath(stage) == Presence::Missing && matches(path.c_str(), next) &&
         Storage.observedSdmmcHealthy() && finishNew(path);
}

bool install(const std::string& path, const FileId& old, uint32_t bytes, uint32_t crc, bool& ownsStage) {
  FileId next;
  if (!matches(path.c_str(), old) || !identify(stage, next) || next.bytes != bytes ||
      (old.cluster && old.cluster == next.cluster) || !recoverLocked(nullptr) || !clearUploadedBookCache(path))
    return false;
  ownsStage = false;
  if (!seal(path, &old, next, crc)) return false;
  if (!Storage.rename(path.c_str(), previous) || !Storage.rename(stage, path.c_str())) {
    recoverLocked(nullptr);
    return false;
  }
  // The staged content was checked just before publication. Confirm both renames before retiring the old allocation.
  return Storage.lookupPath(stage) == Presence::Missing && matches(path.c_str(), next) && matches(previous, old) &&
         Storage.observedSdmmcHealthy() && createMarker(retiring) && Storage.remove(previous) &&
         Storage.remove(retiring) && Storage.remove(intent);
}
}  // namespace usbserial::replacement
