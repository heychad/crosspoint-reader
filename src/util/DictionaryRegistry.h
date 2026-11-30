#pragma once

#include <string>
#include <vector>

#include "DictionaryCancel.h"

// One StarDict dictionary found under /dictionaries or /.dictionaries: a
// subfolder holding <stem>.idx plus <stem>.dict or <stem>.dict.dz.
struct DictionaryEntry {
  std::string name;  // subfolder name (shown to the user, stored in settings)
  std::string stem;  // index basename without .idx
};

namespace DictionaryRegistry {

// Scan /dictionaries/*/ and /.dictionaries/*/ for dictionaries. Folders with
// multiple index stems are ambiguous and skipped. Result is sorted
// case-insensitively by name.
void discover(std::vector<DictionaryEntry>& out);

// Resolve a folder name to its extensionless base path
// ("/dictionaries/<folder>/<stem>" or "/.dictionaries/<folder>/<stem>").
// Returns false if the folder holds no usable dictionary in either root.
bool resolveBasePath(const char* folderName, std::string& basePathOut);

bool isInstalledSource(const std::string& source);

enum class ScanResult { Complete, ReadError, LowMemory, Cancelled };
// The visitor returns true after finding a match. A failed scan may still yield usable entries.
ScanResult visitFallbacks(std::string primaryPath, bool (*visit)(std::string&& basePath, void* context), void* context,
                          DictionaryCancel* cancel = nullptr);

}  // namespace DictionaryRegistry
