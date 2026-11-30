#pragma once

#include <array>
#include <cstdint>
#include <string>

// CrossInk reads "word|status". The optional tab and dictionary path follow the status.
namespace lookuphistory {
enum class Status : char { Direct = 'D', Stem = 'T', AltForm = 'Y', Suggestion = 'S', NotFound = 'X' };

bool append(const std::string& cachePath, const std::string& word, Status status, const std::string& source);

struct Row {
  size_t start = 0;
  size_t length = 0;
  size_t fileLength = 0;
  Status status = Status::NotFound;
  uint32_t fingerprint = 0;
  bool legacy = false;
  char label[80]{};
};
struct Recent {
  std::array<Row, 50> rows;
  size_t count = 0;
};

bool load(const std::string& cache, const std::string& olderCache, Recent& recent);
bool removeEntry(const std::string& cache, const Row& row);
bool readEntry(const std::string& cache, const Row& row, std::string& word, std::string& source);
}  // namespace lookuphistory
