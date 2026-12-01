#pragma once
#include <cstdint>
#include <string_view>

namespace usbserial {
enum class Command {
  None,
  Screenshot,
  Status,
  List,
  MakeDirectory,
  RenameSource,
  Rename,
  Read,
  Write,
  Unknown,
  Progress,
  BadProgressLength,
  BadLength,
  BadPath,
  Timeout
};

// Consume only bytes already available. The browser can split the magic, length, and UTF-8 path across USB packets.
class Decoder {
 public:
  Command feed(uint8_t byte, uint32_t now);
  Command expire(uint32_t now);
  void reset();
  void drain(uint32_t now) {
    state = State::Drain;
    lastByte = now;
  }
  uint16_t payloadLength() const { return expected; }
  uint32_t fileSize() const { return size; }
  const char* path() const { return bytes; }

 private:
  enum class State { Line, Opcode, LengthLow, LengthHigh, Path, FileSize, DiscardLine, Drain };
  State state = State::Line;
  Command pathCommand = Command::None;
  char bytes[256]{};
  uint16_t used = 0, expected = 0;
  uint32_t lastByte = 0, size = 0;
};
}  // namespace usbserial
