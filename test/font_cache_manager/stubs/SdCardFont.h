#pragma once

#include <cstdint>
#include <cstdio>

class SdCardFont {
 public:
  struct PrewarmCall {
    char text[32] = {};
    uint8_t styleMask = 0;
    bool accumulate = true;
  };

  void clearCache() {}
  void releaseResidentCaches() { ++residentReleaseCount; }
  int prewarm(const char* text, uint8_t styleMask, bool, bool, bool accumulate) {
    auto& call = prewarmCalls[prewarmCallCount++];
    if (order) prewarmPosition = (*order)++;
    std::snprintf(call.text, sizeof(call.text), "%s", text);
    call.styleMask = styleMask;
    call.accumulate = accumulate;
    return 0;
  }
  bool failPreparation = false;
  bool lastPrewarmFailed() const { return failPreparation; }
  uint8_t resolveStyle(uint8_t style) const { return resolvedStyles[style & 0x03]; }
  void logStats(const char*) {}
  void resetStats() {}

  PrewarmCall prewarmCalls[4] = {};
  int* order = nullptr;
  int prewarmPosition = -1;
  int prewarmCallCount = 0;
  int residentReleaseCount = 0;
  uint8_t resolvedStyles[4] = {0, 1, 2, 3};
};
