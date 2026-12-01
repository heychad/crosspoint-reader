#pragma once

#include <HyphenationPack.h>

namespace hyphenationreader {
// The currently mapped bank remains pinned until reboot.
void begin();
bool installedAt(size_t index, hyphenation_pack::Entry& entry);
bool restartRequired();
bool codeFromSourcePath(const char* path, char (&code)[3]);
hyphenation_pack::Result install(hyphenation_pack::Input source, const char* expectedCode);
hyphenation_pack::Result remove(const char* code);
}  // namespace hyphenationreader
