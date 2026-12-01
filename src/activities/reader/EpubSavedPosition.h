#pragma once

#include <string>

#include "ProgressRecord.h"

namespace epubposition {
enum class Result { Missing, Loaded, Unavailable };
// Reads native and CrossInk EPUB positions. A failed read leaves the output untouched.
Result load(const std::string& cachePath, progress_record::Fields& position);
}  // namespace epubposition
