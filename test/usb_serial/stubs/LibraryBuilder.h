#pragma once
#include <string_view>

namespace library {
inline bool isLibraryBookFile(std::string_view path) {
  return path.ends_with(".epub") || path.ends_with(".txt") || path.ends_with(".md") || path.ends_with(".xtc") ||
         path.ends_with(".xtch");
}
inline unsigned dirtyMarks;
inline bool markLibraryIndexDirty() {
  ++dirtyMarks;
  return true;
}
}  // namespace library
