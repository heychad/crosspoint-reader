#pragma once
#include <string>
namespace FsHelpers {
inline bool hasMarkdownExtension(std::string_view) { return false; }
inline std::string getFileNameWithoutExtension(std::string_view name) { return std::string(name); }
}  // namespace FsHelpers
