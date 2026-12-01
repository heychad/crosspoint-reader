#include "HyphenationPackReader.h"

#include <AssetCacheStorage.h>
#include <Epub/hyphenation/LanguageRegistry.h>
#include <HyphenationPack.h>
#include <Logging.h>

#include <algorithm>
#include <cstring>

#ifndef SIMULATOR
#include <Arduino.h>
#endif

namespace hyphenationreader {
namespace {
AssetCacheStorage partition;
AssetCacheStorage::Mapping mapping;
hyphenation_pack::Store store;
constexpr size_t bankRegion = AssetCacheStorage::SIZE - 2 * 65536;
bool ready = false;
bool mountReadFailed = false;
bool readFailed = false;

bool inRegion(size_t offset, size_t size) { return offset <= bankRegion && size <= bankRegion - offset; }
void yieldIo() {
#ifndef SIMULATOR
  delay(1);
#endif
}

bool legacyCode(const char* code, uint8_t prefix, uint8_t suffix) {
  return prefix == 2 && suffix == 2 && findLanguageEntry(code) && std::strcmp(code, "en") && std::strcmp(code, "fi");
}
bool localCode(const char* code, uint8_t prefix, uint8_t suffix) {
  return code && code[0] >= 'a' && code[0] <= 'z' && code[1] >= 'a' && code[1] <= 'z' && !code[2] &&
         std::strcmp(code, "en") && prefix == 2 && suffix == 2;
}

bool snapshotMatches() {
  if (!partition.usesSd()) return true;
  for (size_t i = 0; i < store.count(); ++i) {
    hyphenation_pack::Entry entry;
    if (!store.entryAt(i, entry) || entry.offset > mapping.size || entry.size > mapping.size - entry.offset)
      return false;
    uint32_t crc = 0;
    for (size_t done = 0; done < entry.size; done += 16384) {
      crc =
          hyphenation_pack::crc32(mapping.data + entry.offset + done, std::min<size_t>(16384, entry.size - done), crc);
      yieldIo();
    }
    if (crc != entry.checksum) return false;
  }
  return true;
}

bool lookup(const char* code, ExternalHyphenationPatterns& out) {
  hyphenation_pack::Entry entry;
  if (!mapping.data || !store.find(code, entry) || entry.offset > mapping.size ||
      entry.size > mapping.size - entry.offset)
    return false;
  out = {{entry.rootOffset, mapping.data + entry.offset, entry.size}, hyphenation_pack::identity(entry)};
  return true;
}
}  // namespace

void begin() {
  if (ready || !partition.begin()) return;
  AssetCacheStorage::Session session(partition, false);
  if (!session) return;
  readFailed = false;
  hyphenation_pack::Flash flash{};
  flash.size = bankRegion;
  flash.yield = yieldIo;
  flash.read = [](void*, size_t offset, void* bytes, size_t size) {
    const bool ok = inRegion(offset, size) && partition.read(offset, bytes, size);
    if (!ok) readFailed = true;
    return ok;
  };
  flash.write = [](void*, size_t offset, const void* bytes, size_t size) {
    return inRegion(offset, size) && partition.write(offset, bytes, size);
  };
  flash.erase = [](void*, size_t offset, size_t size) {
    return inRegion(offset, size) && partition.erase(offset, size);
  };
  const auto result = store.begin(flash, legacyCode, localCode);
  if (result != hyphenation_pack::Result::Ok && result != hyphenation_pack::Result::Unchanged) {
    LOG_ERR("HYPH", "Cannot read installed dictionaries: %s", hyphenation_pack::resultName(result));
    return;
  }
  ready = true;
  mountReadFailed = readFailed;
  if (!store.count()) {
    if (!session.close()) mountReadFailed = true;
    return;
  }
  if (!partition.map(store.bankOffset(), store.usedBytes(), mapping)) {
    mountReadFailed = true;
    LOG_ERR("HYPH", "Cannot map installed dictionary bank");
    return;
  }
  if (!snapshotMatches()) {
    mapping = {};
    mountReadFailed = true;
    LOG_ERR("HYPH", "SD dictionary snapshot failed verification");
    return;
  }
  if (!session.close()) mountReadFailed = true;
  setExternalHyphenationLookup(lookup);
}

bool installedAt(size_t index, hyphenation_pack::Entry& entry) { return ready && store.entryAt(index, entry); }
bool restartRequired() { return store.needsRestart(); }

bool codeFromSourcePath(const char* path, char (&code)[3]) {
  if (!path) return false;
  const char* slash = std::strrchr(path, '/');
  const char* name = slash ? slash + 1 : path;
  if (std::strlen(name) != 14 || std::strncmp(name, "hyph-", 5) || std::strcmp(name + 7, ".cphyph")) return false;
  const char candidate[3] = {name[5], name[6], 0};
  if (!localCode(candidate, 2, 2)) return false;
  std::memcpy(code, candidate, sizeof(code));
  return true;
}

hyphenation_pack::Result install(hyphenation_pack::Input source, const char* expectedCode) {
  using namespace hyphenation_pack;
  if (!ready || mountReadFailed) return Result::Unavailable;
  if (restartRequired()) return Result::RestartRequired;
  if (!localCode(expectedCode, 2, 2)) return Result::Unsupported;
  Entry entry;
  ValidationOptions options;
  options.expectedCode = expectedCode;
#ifndef SIMULATOR
  uint32_t lastYield = millis();
  options.context = &lastYield;
  options.continueWork = [](void* context) {
    auto& previous = *static_cast<uint32_t*>(context);
    const uint32_t now = millis();
    if (now - previous >= 10) {
      yieldIo();
      previous = now;
    }
    return true;
  };
#endif
  options.maxPayloadSize = store.availablePayloadBytes(expectedCode);
  if (!options.maxPayloadSize) return Result::NoSpace;
  const auto checked = validate(source, localCode, entry, options);
  if (checked != Result::Ok) return checked;
  AssetCacheStorage::Session session(partition, true);
  if (!session) return Result::Unavailable;
  readFailed = false;
  if (partition.usesSd() && (!store.mountedBankMatches() || readFailed)) return Result::Unavailable;
  const auto claim = store.claimEmptyBank();
  const auto result = (claim == Result::Ok || claim == Result::Unchanged) ? store.install(source, &entry) : claim;
  return session.close() ? result : Result::Io;
}

hyphenation_pack::Result remove(const char* code) {
  using namespace hyphenation_pack;
  if (!ready || mountReadFailed) return Result::Unavailable;
  if (restartRequired()) return Result::RestartRequired;
  if (!localCode(code, 2, 2)) return Result::Unsupported;
  Entry entry;
  if (!store.find(code, entry)) return Result::Unchanged;
  AssetCacheStorage::Session session(partition, true);
  if (!session) return Result::Unavailable;
  readFailed = false;
  if (partition.usesSd() && (!store.mountedBankMatches() || readFailed)) return Result::Unavailable;
  const auto result = store.remove(code);
  return session.close() ? result : Result::Io;
}
}  // namespace hyphenationreader
