#pragma once

#include <CheckedStoragePath.h>
#include <HiddenItems.h>
#include <strings.h>

#include "ProtectedPaths.h"

namespace usbserial {
inline bool visible(std::string_view name, bool showHidden) {
  if (!checkedStorageComponentUnits(name) || (!showHidden && name.front() == '.')) return false;
  for (const auto* hidden : FsHelpers::HIDDEN_ITEMS)
    if (name.size() == strlen(hidden) && !strncasecmp(name.data(), hidden, name.size())) return false;
  return true;
}

// For normalized absolute paths used by storage, including spelling resolved from FAT.
inline bool publicCardPath(const std::string& absolute, protectedpaths::PathAccess access) {
  std::string_view path = absolute;
  if (protectedpaths::isSensitivePath(absolute.c_str(), access)) return false;
  if (path.size() < 2 || path.size() > 255 || path.front() != '/' || path.back() == '/') return false;
  path.remove_prefix(1);
  while (!path.empty()) {
    const auto slash = path.find('/');
    const auto name = path.substr(0, slash);
    if (!visible(name, false) || protectedpaths::isShortAlias(name.data(), name.data() + name.size())) return false;
    if (slash == path.npos) return true;
    path.remove_prefix(slash + 1);
  }
  return false;
}
inline bool publicUploadPath(const std::string& absolute) {
  return publicCardPath(absolute, protectedpaths::PathAccess::Write);
}
}  // namespace usbserial
