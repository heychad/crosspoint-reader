#pragma once
#include <stdint.h>
#include <zlib.h>

inline uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* bytes, size_t size) {
  return static_cast<uint32_t>(crc32(crc, bytes, size));
}
