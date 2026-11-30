#pragma once
#include <cstdint>
#include <string>

struct Epub {
  std::string filepath = "/image.epub";
  bool decryptor = false;
  uint32_t optimizerIndexOffset = 0;
  uint16_t optimizerImageCount = 0;
  void loadOptimizerImageIndex();
  bool seedOptimizerImageCache(const char*, int, int, const char*) const;
};
