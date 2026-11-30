#pragma once

#include <cstdint>
#include <optional>

// Maps one optimizer-normalized character to the reader's source coordinate.
class ReferenceCharacterLocator {
 public:
  explicit ReferenceCharacterLocator(uint32_t target) : target(target) {}

  void consume(uint32_t codepoint, uint32_t visibleOffset) {
    const bool whitespace = codepoint == 0x9 || codepoint == 0xA || codepoint == 0xB || codepoint == 0xC ||
                            codepoint == 0xD || codepoint == 0x20 || codepoint == 0xA0 || codepoint == 0x1680 ||
                            (codepoint >= 0x2000 && codepoint <= 0x200A) || codepoint == 0x2028 ||
                            codepoint == 0x2029 || codepoint == 0x202F || codepoint == 0x205F || codepoint == 0x3000 ||
                            codepoint == 0xFEFF;
    if (whitespace) {
      pendingSpace = started;
      return;
    }
    if (pendingSpace) {
      ++characters;
      pendingSpace = false;
    }
    if (!resolved && characters >= target) resolved = visibleOffset;
    ++characters;
    started = true;
  }

  bool hasOffset() const { return resolved.has_value(); }
  uint32_t offsetOrEnd(uint32_t endOffset) const { return resolved.value_or(endOffset); }

 private:
  uint32_t target;
  uint64_t characters = 0;
  std::optional<uint32_t> resolved;
  bool started = false;
  bool pendingSpace = false;
};
