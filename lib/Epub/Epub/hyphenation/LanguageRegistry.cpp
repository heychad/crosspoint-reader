#include "LanguageRegistry.h"

#include <array>
#include <cstring>

#include "HyphenationCommon.h"
#include "generated/hyph-de.trie.h"
#include "generated/hyph-en.trie.h"
#include "generated/hyph-es.trie.h"
#include "generated/hyph-fi.trie.h"
#include "generated/hyph-fr.trie.h"
#include "generated/hyph-it.trie.h"
#include "generated/hyph-pl.trie.h"
#include "generated/hyph-pt.trie.h"
#include "generated/hyph-ru.trie.h"
#include "generated/hyph-sv.trie.h"
#include "generated/hyph-uk.trie.h"

namespace {

// English hyphenation patterns (3/3 minimum prefix/suffix length)
LanguageHyphenator englishHyphenator(en_patterns, isLatinLetter, toLowerLatin, 3, 3);
LanguageHyphenator frenchHyphenator(fr_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator germanHyphenator(de_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator russianHyphenator(ru_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator spanishHyphenator(es_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator italianHyphenator(it_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator swedishHyphenator(sv_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator ukrainianHyphenator(uk_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator polishHyphenator(pl_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator finnishHyphenator(fi_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator portugueseHyphenator(pt_patterns, isLatinLetter, toLowerLatin);

using EntryArray = std::array<LanguageEntry, 11>;

const EntryArray& entries() {
  static const EntryArray kEntries = {{{"english", "en", &englishHyphenator},
                                       {"french", "fr", &frenchHyphenator},
                                       {"german", "de", &germanHyphenator},
                                       {"russian", "ru", &russianHyphenator},
                                       {"spanish", "es", &spanishHyphenator},
                                       {"italian", "it", &italianHyphenator},
                                       {"polish", "pl", &polishHyphenator},
                                       {"swedish", "sv", &swedishHyphenator},
                                       {"ukrainian", "uk", &ukrainianHyphenator},
                                       {"finnish", "fi", &finnishHyphenator},
                                       {"portuguese", "pt", &portugueseHyphenator}}};
  return kEntries;
}

ExternalHyphenationLookup externalLookup = nullptr;
SerializedHyphenationPatterns externalPatterns{0, nullptr, 0};
LanguageHyphenator externalHyphenator(externalPatterns, isLatinLetter, toLowerLatin);

uint32_t toLowerExternal(uint32_t cp) { return isCyrillicLetter(cp) ? toLowerCyrillic(cp) : toLowerLatin(cp); }
bool isPrimaryTag(const char* code) {
  return code && code[0] >= 'a' && code[0] <= 'z' && code[1] >= 'a' && code[1] <= 'z' && !code[2];
}
}  // namespace

// Adapted from CrossPoint Reader PR #3706 (MIT): external pattern provider.
void setExternalHyphenationLookup(ExternalHyphenationLookup lookup) { externalLookup = lookup; }

const LanguageEntry* findLanguageEntry(const char* primaryTag) {
  if (!primaryTag) return nullptr;
  for (const auto& entry : entries())
    if (!std::strcmp(primaryTag, entry.primaryTag)) return &entry;
  return nullptr;
}

const LanguageHyphenator* getLanguageHyphenatorForPrimaryTag(const std::string& primaryTag) {
  const auto* entry = findLanguageEntry(primaryTag.c_str());
  if (!isPrimaryTag(primaryTag.c_str()) || primaryTag.size() != 2) return nullptr;
  if (primaryTag == "en") return &englishHyphenator;
  ExternalHyphenationPatterns found{};
  if (!externalLookup || !externalLookup(primaryTag.c_str(), found)) return entry ? entry->hyphenator : nullptr;
  externalPatterns = found.patterns;
  const bool cyrillic = primaryTag == "ru" || primaryTag == "uk";
  // Legacy packs retain the same word filtering; new local codes need no
  // per-language script registration to use the engine's supported alphabets.
  externalHyphenator.configure(!entry     ? isAlphabetic
                               : cyrillic ? isCyrillicLetter
                                          : isLatinLetter,
                               !entry     ? toLowerExternal
                               : cyrillic ? toLowerCyrillic
                                          : toLowerLatin);
  return &externalHyphenator;
}

uint32_t getLanguagePatternIdentity(const char* primaryTag) {
  if (!isPrimaryTag(primaryTag) || !std::strcmp(primaryTag, "en")) return 0;
  // Built-in pattern changes already require the section format version bump.
  ExternalHyphenationPatterns found{};
  return externalLookup && externalLookup(primaryTag, found) ? found.identity : 0;
}

LanguageEntryView getLanguageEntries() {
  const auto& allEntries = entries();
  return LanguageEntryView{allEntries.data(), allEntries.size()};
}
