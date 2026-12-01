#pragma once
namespace library {
inline unsigned dirtyMarks;
inline bool markLibraryIndexDirty() {
  ++dirtyMarks;
  return true;
}
}  // namespace library
