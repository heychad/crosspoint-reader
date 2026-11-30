#pragma once
#include <algorithm>
#include <cstdint>

// XTC progress is one-based; 100% selects the last bitmap, not the end screen.
inline uint32_t xtcPageForBasisPoints(int basisPoints, uint32_t pageCount) {
  if (pageCount == 0) return 0;
  const uint64_t scaled = (static_cast<uint64_t>(std::clamp(basisPoints, 0, 10000)) * pageCount + 5000) / 10000;
  return static_cast<uint32_t>(std::clamp<uint64_t>(scaled, 1, pageCount) - 1);
}
