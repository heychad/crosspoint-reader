#pragma once

#include <HalStorage.h>

#include <string>
#include <utility>

// Resolve each FAT component before using the absolute path as a reading-state key.
inline bool resolveStoredPathSpelling(std::string& path, bool directory) {
  constexpr size_t maxPathBytes = 255;  // Inky path length limit.
  if (path.size() > maxPathBytes || path.empty() || path.front() != '/') return false;
  if (path == "/") return directory;
  std::string canonical;
  size_t start = 1;
  while (start < path.size()) {
    const auto end = path.find('/', start);
    auto entry = Storage.openChecked(path.substr(0, end).c_str());
    if (!entry || entry.isDirectory() != (directory || end != path.npos)) return false;
    char name[maxPathBytes + 5]{};  // Allow one more complete UTF-8 character to detect truncation.
    const auto n = entry.getName(name, sizeof(name));
    if (!n || canonical.size() + 1 + n > maxPathBytes || entry.hasError() || !entry.close()) return false;
    canonical += '/';
    canonical.append(name, n);
    if (end == path.npos) break;
    start = end + 1;
  }
  path = std::move(canonical);
  return true;
}
