#pragma once
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
struct HalMemory {
  using PsramBuffer = std::unique_ptr<uint8_t[]>;
  struct Stats {
    size_t totalBytes;
  };
  static Stats getPsramHeap() { return {std::getenv("CROSSINK_TEST_NO_PSRAM") ? 0u : 8u * 1024u * 1024u}; }
  static PsramBuffer allocatePsram(size_t n) {
    return getPsramHeap().totalBytes && !std::getenv("CROSSINK_TEST_ALLOC_FAIL")
               ? PsramBuffer(new (std::nothrow) uint8_t[n])
               : nullptr;
  }
};
