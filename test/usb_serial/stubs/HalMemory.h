#pragma once
#include <cstddef>
struct HalMemory {
  struct Heap {
    size_t freeBytes, largestBlockBytes;
  };
  static Heap getInternalHeap() { return {80000, 40000}; }
};
