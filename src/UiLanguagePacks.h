#pragma once

#include <LanguageCache.h>

namespace uilanguagepacks {
// Only a saved selection can activate a pack. Built-in selections do no I/O.
void begin(const char* code, uint64_t generation);
const language_cache::Metadata* mounted();
language_cache::Result inspectFile(const char* path, language_cache::Metadata& metadata);
language_cache::Result installFile(const char* path, const char* confirmedCode, language_cache::Installed& installed);
}  // namespace uilanguagepacks
