#include "UsbSerialCommands.h"

#include "UsbProgressExport.h"

namespace usbserial {
void Decoder::reset() {
  state = State::Line;
  used = expected = 0;
}

Command Decoder::expire(uint32_t now) {
  if (uint32_t(now - lastByte) < (state == State::Path ? 2000U : 1000U)) return Command::None;
  if (state == State::Line && used) return feed('\n', now);
  const bool incomplete = state == State::Opcode || state == State::LengthLow || state == State::LengthHigh ||
                          state == State::Path || state == State::FileSize;
  reset();
  return incomplete ? Command::Timeout : Command::None;
}

Command Decoder::feed(uint8_t byte, uint32_t now) {
  lastByte = now;
  switch (state) {
    case State::Line: {
      if (byte == '\n') {
        std::string_view line(bytes, used);
        reset();
        if (!line.starts_with("CMD:")) return Command::None;
        line.remove_prefix(4);
        const size_t start = line.find_first_not_of(" \t\r");
        const size_t end = line.find_last_not_of(" \t\r");
        return start != line.npos && line.substr(start, end - start + 1) == "SCREENSHOT" ? Command::Screenshot
                                                                                         : Command::None;
      }
      if (used == sizeof(bytes) - 1) {
        state = State::DiscardLine;
        return Command::None;
      }
      bytes[used++] = byte;
      if (used == 4 && std::string_view(bytes, 4) == "CMND") {
        used = 0;
        state = State::Opcode;
      }
      return Command::None;
    }
    case State::Opcode:
      if (byte == 'S') {
        reset();
        return Command::Status;
      }
      switch (byte) {
        case 'P':
          pathCommand = Command::Progress;
          break;
        case 'A':
          pathCommand = Command::List;
          break;
        case 'K':
          pathCommand = Command::MakeDirectory;
          break;
        case 'N':
          pathCommand = Command::RenameSource;
          break;
        case 'T':
          pathCommand = Command::Read;
          break;
        case 'W':
          pathCommand = Command::Write;
          break;
        default:
          state = State::Drain;
          return Command::Unknown;
      }
      state = State::LengthLow;
      return Command::None;
    case State::LengthLow:
      expected = byte;
      state = State::LengthHigh;
      return Command::None;
    case State::LengthHigh:
      expected |= uint16_t(byte) << 8;
      if (pathCommand == Command::Progress) {
        state = State::Drain;
        return expected && expected <= MAX_PROGRESS_REQUEST ? Command::Progress : Command::BadProgressLength;
      }
      if (!expected || expected >= sizeof(bytes)) {
        state = State::Drain;
        return Command::BadLength;
      }
      state = State::Path;
      return Command::None;
    case State::Path:
      if (!byte || byte < 32 || byte == 127) {
        state = State::Drain;
        return Command::BadPath;
      }
      bytes[used++] = byte;
      if (used != expected) return Command::None;
      bytes[used] = 0;
      if (pathCommand == Command::RenameSource) {
        pathCommand = Command::Rename;
        state = State::LengthLow;
        used = 0;
        return Command::RenameSource;
      }
      if (pathCommand == Command::Write) {
        state = State::FileSize;
        used = 0;
        size = 0;
        return Command::None;
      }
      reset();
      return pathCommand;
    case State::FileSize:
      size |= uint32_t(byte) << (8 * used++);
      if (used != 4) return Command::None;
      reset();
      return Command::Write;
    case State::DiscardLine:
      if (byte == '\n') reset();
      return Command::None;
    case State::Drain:
      return Command::None;
  }
  return Command::None;
}
}  // namespace usbserial
