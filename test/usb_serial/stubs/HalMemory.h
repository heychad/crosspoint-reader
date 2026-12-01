#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
struct HalMemory {
  struct PsramDeleter {
    void operator()(uint8_t* p) const { std::free(p); }
  };
  using PsramBuffer = std::unique_ptr<uint8_t[], PsramDeleter>;
  static inline bool failAllocation = false;
  static PsramBuffer allocatePsram(size_t n) {
    return PsramBuffer(failAllocation ? nullptr : static_cast<uint8_t*>(std::malloc(n)));
  }
  struct Heap {
    size_t freeBytes, largestBlockBytes;
  };
  static Heap getInternalHeap() { return {80000, 40000}; }
};
