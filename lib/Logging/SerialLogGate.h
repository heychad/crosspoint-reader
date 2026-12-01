#pragma once
#include <atomic>
#include <cstdint>

// The command loop owns a response line across short USB writes. Other tasks
// still record log messages in the crash ring while that line is on the wire.
class SerialLogGate {
 public:
  bool beginLog() {
    if (!(users.fetch_add(1) & frame)) return true;
    endLog();
    return false;
  }
  void endLog() { users.fetch_sub(1); }
  bool claimFrame() { return !(users.fetch_or(frame) & frame); }
  bool logsDrained() const { return users.load() == frame; }
  void releaseFrame() { users.fetch_and(~frame); }

 private:
  static constexpr uint32_t frame = uint32_t{1} << 31;
  std::atomic<uint32_t> users{0};
};
inline SerialLogGate serialLogGate;
