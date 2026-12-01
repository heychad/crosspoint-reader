#include "UsbSerialUpload.h"

#include <LibraryBuilder.h>
#include <StoredPathSpelling.h>
#include <esp_rom_crc.h>
#include <strings.h>

#include <algorithm>

#include "ProtectedPaths.h"
#include "UsbSerialPath.h"
#include "util/BookMove.h"

namespace usbserial {
using Presence = HalStorage::PathStatus;
constexpr auto stage = protectedpaths::USB_UPLOAD_STAGE;

namespace {
// Resolve the deepest existing parent before creating folders. FAT can open a long name through a different spelling.
bool resolveUploadParent(std::string& path) {
  size_t slash = path.rfind('/');
  while (slash) {
    auto parent = path.substr(0, slash);
    const auto state = Storage.lookupPath(parent.c_str());
    if (state == Presence::Failed) return false;
    if (state == Presence::Present) {
      if (!resolveStoredPathSpelling(parent, true)) return false;
      path.replace(0, slash, parent);
      break;
    }
    slash = parent.rfind('/');
  }
  return publicUploadPath(path);
}
}  // namespace

const char* Upload::begin(std::string path, uint32_t length) {
  struct Request {
    Upload& upload;
    std::string& path;
    uint32_t length;
    const char* error;
  } request{*this, path, length, "ERR:write\n"};
  Storage.withStorageLock(
      [](void* raw) {
        auto& request = *static_cast<Request*>(raw);
        request.error = request.upload.beginLocked(std::move(request.path), request.length);
        return true;
      },
      &request);
  return request.error;
}

const char* Upload::beginLocked(std::string path, uint32_t length) {
  if (!publicUploadPath(path) || !resolveUploadParent(path)) return "ERR:invalid_path\n";
  if (bookmove::pending()) return "ERR:book_move_pending\n";
  if (!replacement::recover()) return "ERR:recovery_pending\n";
  const auto presence = Storage.lookupPath(path.c_str());
  replacing = presence == Presence::Present;
  if (replacing && (path.size() < 5 || strcasecmp(path.c_str() + path.size() - 5, ".epub")))
    return "ERR:target_exists\n";
  if (presence == Presence::Failed || (replacing && !replacement::resolveExisting(path, original)))
    return "ERR:write\n";
  const auto slash = path.rfind('/');
  if (slash == path.npos || (slash && !Storage.ensureDirectoryExists(path.substr(0, slash).c_str())) ||
      !Storage.ensureDirectoryExists("/.crosspoint"))
    return "ERR:mkdir_failed\n";
  file = Storage.openChecked(stage, O_RDWR | O_CREAT | O_TRUNC);
  ownsStage = file && !file.isDirectory();
  if (!ownsStage || !Storage.captureMutationMarker(marker) || !Storage.observedSdmmcHealthy() ||
      (!length && !finishWriting()))
    return "ERR:fopen\n";
  expected = length;
  destination = std::move(path);
  return nullptr;
}

Upload::Step Upload::receive(uint8_t byte) {
  if (written < expected) {
    buffer[used++] = byte;
    if (used < std::min<uint32_t>(256, expected - written)) return Step::More;
    const auto writeChunk = [](void* context) {
      auto& u = *static_cast<Upload*>(context);
      return Storage.mutationMarkerUnchanged(u.marker) && u.file.write(u.buffer, u.used) == u.used && u.file.sync() &&
             !u.file.hasError() && Storage.captureMutationMarker(u.marker);
    };
    if (!Storage.withStorageLock(writeChunk, this)) return Step::Error;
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
  Storage.withStorageLock(
      [](void* context) {
        auto& upload = *static_cast<Upload*>(context);
        const bool owned = upload.ownsStage && Storage.mutationMarkerUnchanged(upload.marker);
        const bool closed = !upload.file || upload.file.close();
        upload.ownsStage = false;
        return !owned || (closed && Storage.observedSdmmcHealthy() && Storage.remove(stage));
      },
      this);
}

bool Upload::finishWriting() {
  const auto closeWriter = [](void* context) {
    auto& u = *static_cast<Upload*>(context);
    return Storage.mutationMarkerUnchanged(u.marker) && u.file.sync() && u.file.close() &&
           Storage.beginMutationSnapshot(u.snapshot) && Storage.captureMutationMarker(u.marker);
  };
  if (!Storage.withStorageLock(closeWriter, this)) return false;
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
    if (!Storage.mutationSnapshotUnchanged(upload.snapshot) || bookmove::pending() || !Storage.observedSdmmcHealthy())
      return false;
    if (upload.replacing) {
      return library::markLibraryIndexDirty() &&
             replacement::install(upload.destination, upload.original, upload.expected, upload.diskCrc,
                                  upload.ownsStage);
    }
    return replacement::publishNew(upload.destination, upload.expected, upload.diskCrc, upload.ownsStage);
  };
  const bool saved = Storage.withStorageLock(publish, this);
  if (saved) ownsStage = false;
  return saved;
}
}  // namespace usbserial
