#pragma once

#include <cstddef>
#include <cstdint>

struct PublisherPageMarker {
  static constexpr size_t LABEL_BYTES = 16;
  int16_t y = 0;
  char label[LABEL_BYTES]{};
};
