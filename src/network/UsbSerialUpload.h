#pragma once
#include <HalStorage.h>

#include <string>

#include "UsbReplacement.h"

namespace usbserial {
// Home owns the transfer. Close the stream before handing the raw SD card to USB Drive.
class Upload {
 public:
  enum class Step { More, Ack, Verify, Saved, Error };
  const char* begin(std::string path, uint32_t length);
  Step receive(uint8_t byte);
  Step verify();
  uint32_t verifiedBytes() const { return verified; }
  void cancel();
  const char* error = "ERR:write\n";

 private:
  std::string destination;
  uint32_t expected = 0, written = 0, verified = 0, hostCrc = 0, diskCrc = 0;
  uint16_t used = 0;
  bool ownsStage = false, replacing = false;
  replacement::FileId original{};
  HalStorage::MutationMarker marker{};
  uint8_t buffer[1024]{};
  HalFile file;
  const char* beginLocked(std::string path, uint32_t length);
  bool finishWriting();
  bool publish();
  HalStorage::MutationSnapshot snapshot{};
};
}  // namespace usbserial
