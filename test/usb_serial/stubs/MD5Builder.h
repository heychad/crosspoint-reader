#pragma once

#include <zlib.h>

#include <cstdint>
#include <cstring>
#include <string>

// An observable digest for checking exactly which bytes the document sampler passed to Arduino.
class MD5Builder {
 public:
  void begin() { crc = 0; }
  void add(const char* text) { crc = crc32(crc, reinterpret_cast<const Bytef*>(text), std::strlen(text)); }
  void add(uint8_t* data, size_t length) { crc = crc32(crc, data, length); }
  void calculate() {}
  std::string toString() const { return std::to_string(crc); }

 private:
  uLong crc = 0;
};
