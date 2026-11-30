#pragma once

#include <cstddef>

// Writes an empty string when the reader has no valid local date or the label would be truncated.
bool formatDisplayDate(char* text, size_t size);
