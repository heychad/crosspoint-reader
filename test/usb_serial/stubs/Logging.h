#pragma once
#include <SerialLogGate.h>

#define LOG_ERR(...) ((void)0)
#define LOG_DBG(...) ((void)0)

#include <algorithm>
#include <cstdint>
#include <string>
struct Port {
  std::string input, output;
  bool attached = true;
  size_t writable = 1000;
  explicit operator bool() const { return attached; }
  int available() const { return input.size(); }
  int availableForWrite() const { return 1024; }  // The actual write can accept fewer bytes.
  int read() {
    if (input.empty()) return -1;
    const auto c = static_cast<unsigned char>(input.front());
    input.erase(0, 1);
    return c;
  }
  size_t write(const uint8_t* data, size_t n) {
    if (serialLogGate.beginLog()) {  // Simulate a background log at every short write.
      output += "[background log]\n";
      serialLogGate.endLog();
    }
    const auto count = std::min(writable, n);
    output.append(reinterpret_cast<const char*>(data), count);
    return count;
  }
};
inline Port logSerial;
