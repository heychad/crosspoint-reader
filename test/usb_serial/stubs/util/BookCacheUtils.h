#pragma once
#include <string>
inline std::string lastCleared;
inline bool clearUploadedBookCache(const std::string& path) {
  lastCleared = path;
  return true;
}
