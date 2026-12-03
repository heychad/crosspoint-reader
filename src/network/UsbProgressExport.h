#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

class GfxRenderer;

namespace usbserial {
constexpr size_t MAX_PROGRESS_REQUEST = 12288;
// Consumes a complete CRC-checked Inky request and emits one uninterrupted response frame.
bool answerProgress(const uint8_t* input, size_t length, bool (*write)(std::string_view), GfxRenderer& renderer,
                    bool& applied);
}  // namespace usbserial
