#pragma once

#include <string>

// CrossInk reads "word|status". The optional tab and dictionary path follow the status.
namespace lookuphistory {
enum class Status : char { Direct = 'D', Stem = 'T', AltForm = 'Y', Suggestion = 'S', NotFound = 'X' };

bool append(const std::string& cachePath, const std::string& word, Status status, const std::string& source);
}  // namespace lookuphistory
