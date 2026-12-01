#include "HyphenationPackReader.h"

#include <Epub/hyphenation/LanguageRegistry.h>
#include <HalFlashPartition.h>
#include <HyphenationPack.h>
#include <Logging.h>

#include <cstring>

#ifndef SIMULATOR
#include <Arduino.h>
#endif

namespace hyphenationreader {
namespace {
HalFlashPartition partition;
HalFlashPartition::Mapping mapping;
hyphenation_pack::Store store;

bool legacyCode(const char* code, uint8_t prefix, uint8_t suffix) {
  return prefix == 2 && suffix == 2 && findLanguageEntry(code) && std::strcmp(code, "en") && std::strcmp(code, "fi");
}
bool localCode(const char* code, uint8_t prefix, uint8_t suffix) {
  return code && code[0] >= 'a' && code[0] <= 'z' && code[1] >= 'a' && code[1] <= 'z' && !code[2] &&
         std::strcmp(code, "en") && prefix == 2 && suffix == 2;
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
  if (mapping.data || !partition.begin(false)) return;
  // Last two 64 KiB slots belong to the UI-language cache. Only accept the
  // X4 Pro's standard partition here; compact layouts can use an SD image.
  constexpr size_t x4ProPartition = 0x360000;
  constexpr size_t bankRegion = x4ProPartition - 2 * 65536;
  if (partition.size() != x4ProPartition) return;
  hyphenation_pack::Flash flash{};
  flash.size = bankRegion;
#ifndef SIMULATOR
  flash.yield = [] { delay(1); };
#endif
  flash.read = [](void*, size_t offset, void* bytes, size_t size) {
    return offset <= bankRegion && size <= bankRegion - offset && partition.read(offset, bytes, size);
  };
  const auto result = store.begin(flash, legacyCode, localCode);
  if (result != hyphenation_pack::Result::Ok && result != hyphenation_pack::Result::Unchanged) {
    LOG_ERR("HYPH", "Cannot read installed dictionaries: %s", hyphenation_pack::resultName(result));
    return;
  }
  if (!store.count()) return;
  if (!partition.map(store.bankOffset(), store.usedBytes(), mapping)) {
    LOG_ERR("HYPH", "Cannot map installed dictionary bank");
    return;
  }
  setExternalHyphenationLookup(lookup);
}
}  // namespace hyphenationreader
