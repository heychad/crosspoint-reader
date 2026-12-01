#include "UsbSerialUpload.h"

#include <LibraryBuilder.h>
#include <esp_rom_crc.h>
#include <strings.h>

#include <algorithm>

#include "ProtectedPaths.h"
#include "util/BookMove.h"

namespace usbserial {
using Presence = HalStorage::PathStatus;
constexpr auto stage = protectedpaths::USB_UPLOAD_STAGE;

const char* Upload::begin(std::string path, uint32_t length) {
  if (path.size() < 6 || strcasecmp(path.c_str() + path.size() - 5, ".epub") ||
      protectedpaths::isSensitivePath(path.c_str(), protectedpaths::PathAccess::Write))
    return "ERR:invalid_path\n";
  if (bookmove::pending()) return "ERR:book_move_pending\n";
  const auto presence = Storage.lookupPath(path.c_str());
  if (presence == Presence::Present) return "ERR:destination_exists\n";
  if (presence != Presence::Missing) return "ERR:write\n";
  const auto slash = path.rfind('/');
  if (slash == path.npos || (slash && !Storage.ensureDirectoryExists(path.substr(0, slash).c_str())) ||
      !Storage.ensureDirectoryExists("/.crosspoint"))
    return "ERR:mkdir_failed\n";
  file = Storage.openChecked(stage, O_RDWR | O_CREAT | O_TRUNC);
  ownsStage = file && !file.isDirectory();
  if (!ownsStage || !Storage.observedSdmmcHealthy() || (!length && !finishWriting())) return "ERR:fopen\n";
  expected = length;
  destination = std::move(path);
  return nullptr;
}

Upload::Step Upload::receive(uint8_t byte) {
  if (written < expected) {
    buffer[used++] = byte;
    if (used < std::min<uint32_t>(256, expected - written)) return Step::More;
    if (file.write(buffer, used) != used || !file.sync() || file.hasError() || !Storage.observedSdmmcHealthy())
      return Step::Error;
    written += used;
    used = 0;
    if (written == expected) return finishWriting() ? Step::Verify : Step::Error;
    return Step::Ack;
  }
  hostCrc |= uint32_t(byte) << (8 * used++);
  if (used != 4) return Step::More;
  if (diskCrc != hostCrc) {
    error = "ERR:crc\n";
    return Step::Error;
  }
  return publish() ? Step::Saved : Step::Error;
}

void Upload::cancel() {
  if (file) file.close();
  if (ownsStage && Storage.observedSdmmcHealthy()) Storage.remove(stage);
  ownsStage = false;
}

bool Upload::finishWriting() {
  if (!file.sync() || !file.close() || !Storage.beginMutationSnapshot(snapshot)) return false;
  file = Storage.openChecked(stage);
  if (!file || file.isDirectory() || file.fileSize64() != written) return false;
  return written || file.close();
}

Upload::Step Upload::verify() {
  if (!Storage.mutationSnapshotUnchanged(snapshot)) return Step::Error;
  // Read sequentially before the last ACK. Inky extends that deadline on BUSY, but its final OK deadline is fixed.
  for (unsigned i = 0; i < 16 && verified < expected; ++i) {
    const size_t n = std::min<size_t>(sizeof(buffer), expected - verified);
    if (file.read(buffer, n) != int(n) || file.hasError()) return Step::Error;
    diskCrc = esp_rom_crc32_le(diskCrc, buffer, n);
    verified += n;
  }
  if (verified < expected) return Step::Verify;
  return file.close() && Storage.mutationSnapshotUnchanged(snapshot) ? Step::Ack : Step::Error;
}

bool Upload::publish() {
  const auto publish = [](void* context) {
    auto& upload = *static_cast<Upload*>(context);
    if (!Storage.mutationSnapshotUnchanged(upload.snapshot) || bookmove::pending() ||
        Storage.lookupPath(upload.destination.c_str()) != Presence::Missing || !Storage.observedSdmmcHealthy())
      return false;
    if (!library::markLibraryIndexDirty()) return false;
    return Storage.rename(stage, upload.destination.c_str());
  };
  const bool saved = Storage.withStorageLock(publish, this);
  if (saved) ownsStage = false;
  return saved;
}
}  // namespace usbserial
