#pragma once

#include <LanguageCache.h>

namespace uilanguagepacks {
// Allocated only while choosing an SD pack. Offsets survive row sorting.
struct Catalog {
  static constexpr size_t MAX_FILES = 64;
  struct Row {
    uint16_t label, code, filename;
    bool duplicate;
  };
  Row rows[MAX_FILES]{};
  const char* labels[MAX_FILES + 1]{};
  char text[8192];
  size_t count = 0, used = 0;
  language_cache::Result discover();
};
}  // namespace uilanguagepacks
