#pragma once

#include <algorithm>
#include <cstdint>

namespace autoturn {
constexpr uint8_t MinimumSeconds = 5;
constexpr uint8_t MaximumSeconds = 120;
constexpr uint8_t DefaultSeconds = 30;

constexpr uint8_t fromCrossInk(uint16_t seconds) {
  return seconds ? static_cast<uint8_t>(std::clamp<uint16_t>(seconds, MinimumSeconds, MaximumSeconds)) : 0;
}
}  // namespace autoturn
