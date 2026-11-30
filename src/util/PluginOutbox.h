#pragma once

#include <cstddef>
#include <string>

namespace pluginoutbox {
constexpr size_t MAX_BYTES = 4 * 1024;
constexpr size_t MAX_LINE = 512;
bool read(const std::string& path, std::string& out);
bool append(const std::string& path, const std::string& line);
bool acknowledge(const std::string& path, const std::string& snapshot, size_t consumed);
}  // namespace pluginoutbox
