#pragma once
#include <HalMemory.h>

namespace serialization {
struct PsramJsonHeap {
  static void* allocate(size_t size) { return HalMemory::allocatePsram(size).release(); }
  static void release(void* ptr) { HalMemory::PsramDeleter{}(static_cast<uint8_t*>(ptr)); }
};
}  // namespace serialization
