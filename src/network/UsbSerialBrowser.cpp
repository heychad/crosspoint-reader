#include "UsbSerialBrowser.h"

#include <Arduino.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <SerialLogGate.h>
#include <StoredPathSpelling.h>
#include <esp_rom_crc.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>

#include "CrossPointSettings.h"
#include "ProtectedPaths.h"
#include "UsbProgressBooks.h"
#include "UsbProgressExport.h"
#include "UsbSerialCommands.h"
#include "UsbSerialPath.h"
#include "UsbSerialUpload.h"
#include "network/sync/PathDirectoryScan.h"
#include "util/BookMoveObserved.h"

namespace usbserial {
namespace {
Decoder decoder;
std::string renameSource;
std::unique_ptr<Upload> upload;
uint32_t lastUploadByte = 0, lastReport = 0;
bool verifying = false;
struct ProgressRequest {
  HalMemory::PsramBuffer bytes;
  size_t length = 0, received = 0;
  uint32_t lastByte = 0;
};
ProgressRequest progress;

bool writeClaimed(std::string_view line) {
  const auto started = millis();
  while (!serialLogGate.logsDrained()) {
    if (uint32_t(millis() - started) >= 1000) return false;
    delay(1);
  }
  while (!line.empty() && logSerial) {
    const size_t n = logSerial.write(reinterpret_cast<const uint8_t*>(line.data()), line.size());
    if (n > line.size()) return false;
    line.remove_prefix(n);
    if (line.empty()) return true;
    if (uint32_t(millis() - started) >= 1000) break;
    delay(1);
  }
  return false;
}

bool writeLine(std::string_view line) {
  if (!serialLogGate.claimFrame()) return false;
  const bool ok = writeClaimed(line);
  serialLogGate.releaseFrame();
  return ok;
}

void finishProgress() {
  if (progress.bytes) serialLogGate.releaseFrame();
  progress = {};
}

std::string directoryPath(std::string_view raw, bool showHidden, protectedpaths::PathAccess access,
                          bool rejectAliases = false) {
  if (raw == "/sdcard" || raw.starts_with("/sdcard/")) raw.remove_prefix(7);
  if (!raw.empty() && raw.front() == '/') raw.remove_prefix(1);
  std::string path;
  while (!raw.empty()) {
    const auto slash = raw.find('/');
    const auto name = raw.substr(0, slash);
    if (!name.empty()) {
      if (!visible(name, showHidden) ||
          (rejectAliases && protectedpaths::isShortAlias(name.data(), name.data() + name.size())))
        return {};
      path += '/';
      path.append(name);
    }
    if (slash == raw.npos) break;
    raw.remove_prefix(slash + 1);
  }
  if (path.empty()) path = "/";
  return protectedpaths::isSensitivePath(path.c_str(), access) ? std::string{} : path;
}

struct Download {
  HalFile file;
  HalStorage::MutationSnapshot snapshot{};
  uint8_t buffer[1024]{};
  size_t offset = 0, buffered = 0;
  uint32_t remaining = 0, crc = 0, lastWrite = 0;
  bool trailer = false, ownsFrame = false;
  ~Download() {
    if (ownsFrame) serialLogGate.releaseFrame();
  }

  void appendLe32(uint32_t value) {
    for (int i = 0; i < 4; ++i) buffer[buffered++] = static_cast<uint8_t>(value >> (i * 8));
  }

  const char* begin(const std::string& path) {
    if (!Storage.beginMutationSnapshot(snapshot)) return "ERR:fopen\n";
    file = Storage.openChecked(path.c_str());
    if (!file || file.hasError()) return "ERR:fopen\n";
    if (file.isDirectory()) return "ERR:is_directory\n";
    const uint64_t size = file.fileSize64();
    if (size > UINT32_MAX) return "ERR:too_large\n";
    if (file.hasError() || !Storage.mutationSnapshotUnchanged(snapshot)) return "ERR:fopen\n";
    ownsFrame = serialLogGate.claimFrame();
    if (!ownsFrame) return "ERR:busy\n";
    remaining = static_cast<uint32_t>(size);
    memcpy(buffer, "READY\n", 6);
    buffered = 6;
    appendLe32(remaining);
    lastWrite = millis();
    return nullptr;
  }

  enum class Step { Pending, Complete, Failed };
  Step pump() {
    if (uint32_t(millis() - lastWrite) >= 5000) return Step::Failed;
    if (!serialLogGate.logsDrained()) return Step::Pending;
    for (int i = 0; i < 8; ++i) {
      if (!trailer && !Storage.mutationSnapshotUnchanged(snapshot)) return Step::Failed;
      if (offset == buffered) {
        offset = buffered = 0;
        if (remaining) {
          const size_t count = std::min<size_t>(remaining, sizeof(buffer));
          if (file.read(buffer, count) != static_cast<int>(count) || file.hasError()) return Step::Failed;
          buffered = count;
          remaining -= count;
          crc = esp_rom_crc32_le(crc, buffer, count);
        } else {
          if (!file.close() || !Storage.mutationSnapshotUnchanged(snapshot)) return Step::Failed;
          appendLe32(crc);
          trailer = true;
        }
      }
      const int space = logSerial.availableForWrite();
      if (space <= 0) return Step::Pending;
      const size_t request = std::min<size_t>(space, buffered - offset);
      const size_t written = logSerial.write(buffer + offset, request);
      if (written > request) return Step::Failed;
      if (!written) return Step::Pending;
      offset += written;
      lastWrite = millis();
      if (trailer && offset == buffered) return Step::Complete;
    }
    return Step::Pending;
  }
};
std::unique_ptr<Download> download;
// On a truncated binary reply, keep log text off the wire until the host starts a new request or disconnects.
bool truncatedFrame = false;

struct Listing {
  std::string path;
  std::string expectedDirectory;
  bool showHidden;
  bool found = false;
  // Reuse one buffer for a wire path (up to 255 bytes) and one FAT long name.
  char output[256 + sizeof(wirecheck::DirectoryEntry::name)]{};
  wirecheck::PathDirectoryScan scan;
  Listing(std::string path, std::string expected, bool showHidden, HalStorage::MutationSnapshot snapshot)
      : path(std::move(path)),
        expectedDirectory(std::move(expected)),
        showHidden(showHidden),
        scan(Storage, snapshot, this->path.c_str(), {this, connected, emit}) {}
  static bool connected(void*) { return bool(logSerial); }
  static bool emit(void* context, const wirecheck::DirectoryEntry& entry) {
    auto& list = *static_cast<Listing*>(context);
    if (!list.expectedDirectory.empty()) {
      if (list.expectedDirectory == entry.name) list.found = entry.directory;
      return true;
    }
    if (!visible(entry.name, list.showHidden)) return true;
    const int pathSize =
        snprintf(list.output, sizeof(list.output), "%s/%s", list.path == "/" ? "" : list.path.c_str(), entry.name);
    if (pathSize < 0 || size_t(pathSize) >= sizeof(list.output)) return false;
    if (protectedpaths::isSensitivePath(list.output)) return true;
    const int length = entry.directory ? snprintf(list.output, sizeof(list.output), "d|%s\n", entry.name)
                                       : snprintf(list.output, sizeof(list.output), "f|%s|%llu|0\n", entry.name,
                                                  static_cast<unsigned long long>(entry.size));
    return length > 0 && size_t(length) < sizeof(list.output) && writeLine(std::string_view(list.output, length));
  }
};
std::unique_ptr<Listing> listing;

void beginDirectory(const char* input, bool create) {
  const bool hidden = SETTINGS.showHiddenFiles;
  auto path =
      directoryPath(input, hidden, create ? protectedpaths::PathAccess::Write : protectedpaths::PathAccess::Read);
  if (path.empty()) {
    writeLine("ERR:protected_path\n");
    return;
  }
  if (create) {
    const auto present = Storage.lookupPath(path.c_str());
    if (present == HalStorage::PathStatus::Failed ||
        (present == HalStorage::PathStatus::Missing && !Storage.mkdir(path.c_str(), true))) {
      writeLine("ERR:mkdir_failed\n");
      return;
    }
  }
  HalStorage::MutationSnapshot snapshot;
  if (!Storage.beginMutationSnapshot(snapshot)) {
    writeLine("ERR:list_failed\n");
    return;
  }
  auto dir = Storage.openChecked(path.c_str());
  if (!dir) {
    writeLine("ERR:opendir\n");
    return;
  }
  const bool isDirectory = dir.isDirectory();
  std::string expected;
  if (create && isDirectory && path != "/") {
    char name[256];
    const size_t n = dir.getName(name, sizeof(name));
    if (!n || n >= sizeof(name) || !visible(std::string_view(name, n), hidden)) {
      dir.close();
      writeLine("ERR:mkdir_not_visible\n");
      return;
    }
    expected.assign(name, n);
    const auto slash = path.rfind('/');
    path.resize(slash ? slash : 1);
  }
  if (!dir.close() || !Storage.mutationSnapshotUnchanged(snapshot)) {
    writeLine("ERR:list_failed\n");
    return;
  }
  if (!isDirectory) {
    writeLine("ERR:not_directory\n");
    return;
  }
  if (create && expected.empty()) {
    writeLine("OK\n");  // The root directory has no parent entry.
    return;
  }
  listing = makeUniqueNoThrow<Listing>(std::move(path), std::move(expected), hidden, snapshot);
  if (!listing) {
    writeLine("ERR:list_failed\n");
    return;
  }
  if (!create && !writeLine("DIR:" + listing->path + "\n")) listing.reset();
}

const char* renameBook(std::string from, const char* input) {
  auto to = directoryPath(input, false, protectedpaths::PathAccess::Write, true);
  if (from.empty() || to.empty() || from == "/" || to == "/") return "ERR:protected_path\n";
  if (!bookmove::managedBook(from) || !bookmove::managedBook(to)) return "ERR:invalid_path\n";
  if (bookmove::pending() || !replacement::recover()) return "ERR:recovery_pending\n";
  HalStorage::MutationSnapshot snapshot;
  if (!Storage.beginMutationSnapshot(snapshot)) return "ERR:busy\n";
  using Presence = HalStorage::PathStatus;
  const auto source = Storage.lookupPath(from.c_str());
  if (source == Presence::Missing) return "ERR:not_found\n";
  if (source != Presence::Present || !resolveStoredPathSpelling(from, false)) return "ERR:rename_failed\n";
  const auto target = Storage.lookupPath(to.c_str());
  if (target == Presence::Present) return "ERR:target_exists\n";
  if (target != Presence::Missing) return "ERR:rename_failed\n";
  const auto slash = to.rfind('/');
  auto parent = to.substr(0, slash ? slash : 1);
  if (!resolveStoredPathSpelling(parent, true)) return "ERR:invalid_path\n";
  if (slash) to.replace(0, slash, parent);
  if (directoryPath(from, false, protectedpaths::PathAccess::Remove, true) != from ||
      directoryPath(to, false, protectedpaths::PathAccess::Write, true) != to)
    return "ERR:protected_path\n";
  switch (bookmove::moveIfUnchanged(from, to, snapshot)) {
    case bookmove::Result::Moved:
      return nullptr;
    case bookmove::Result::Busy:
      return "ERR:busy\n";
    case bookmove::Result::RecoveryRequired:
      return "ERR:recovery_pending\n";
    case bookmove::Result::Invalid:
      return "ERR:invalid_path\n";
    case bookmove::Result::Conflict:
      return "ERR:conflict\n";
    case bookmove::Result::InsufficientSpace:
      return "ERR:insufficient_space\n";
    case bookmove::Result::NothingPending:
    case bookmove::Result::Unavailable:
      return "ERR:rename_failed\n";
  }
  return "ERR:rename_failed\n";
}

Event pollProgress(bool home, GfxRenderer& renderer) {
  if (!home || !logSerial || uint32_t(millis() - progress.lastByte) >= 5000) {
    if (logSerial) writeClaimed(home ? "ERR:timeout\n" : "ERR:not_on_home\n");
    finishProgress();
    decoder.drain(millis());
    return Event::None;
  }
  for (unsigned i = 0; i < 256 && logSerial.available(); ++i) {
    const int byte = logSerial.read();
    if (byte < 0) break;
    progress.lastByte = millis();
    progress.bytes[progress.received++] = static_cast<uint8_t>(byte);
    if (progress.received <= progress.length &&
        (progress.received % 256 == 0 || progress.received == progress.length)) {
      if (!writeClaimed("\x06")) {
        finishProgress();
        decoder.drain(millis());
      }
      break;
    }
    if (progress.received == progress.length + 4) {
      const uint32_t crc = esp_rom_crc32_le(0, progress.bytes.get(), progress.length);
      bool match = true;
      for (int j = 0; j < 4; ++j) match &= progress.bytes[progress.length + j] == static_cast<uint8_t>(crc >> (8 * j));
      bool applied = false;
      const bool sent = match ? answerProgress(progress.bytes.get(), progress.length, writeClaimed, renderer, applied)
                              : writeClaimed("ERR:sync_crc\n");
      if (sent) {
        finishProgress();
      } else {
        // Keep logs out of a truncated response until the client starts another command or disconnects.
        progress = {};
        truncatedFrame = true;
      }
      if (match && sent)
        decoder.reset();
      else
        decoder.drain(millis());
      if (applied) return Event::ProgressApplied;
      break;
    }
  }
  return Event::Activity;
}

Event dispatch(Command command, bool home, bool reader) {
#if !defined(FREEINK_DEVICE_X4PRO) || !FREEINK_DEVICE_X4PRO
  if (command == Command::Status || command == Command::List || command == Command::MakeDirectory ||
      command == Command::Read || command == Command::Write || command == Command::RenameSource ||
      command == Command::Rename || command == Command::Progress)
    command = Command::Unknown;
#endif
  if (command != Command::Rename && command != Command::None) std::string{}.swap(renameSource);
  switch (command) {
    case Command::Status: {
      if (!home && !reader) {
        writeLine("ERR:not_on_home\n");
        return Event::None;
      }
      const auto heap = HalMemory::getInternalHeap();
      char status[224];
      const int size = snprintf(status, sizeof(status),
                                "STATUS:protocol=1,progress_sync=0,device=x4-pro,firmware=%s,free=%zu,largest=%zu\n",
                                CROSSPOINT_VERSION, heap.freeBytes, heap.largestBlockBytes);
      if (size <= 0 || size >= static_cast<int>(sizeof(status))) {
        writeLine("ERR:status\n");
        return Event::None;
      }
      return writeLine(status) ? Event::Activity : Event::None;
    }
    case Command::Progress: {
      if (!home) {
        writeLine("ERR:not_on_home\n");
        return Event::None;
      }
      const auto length = decoder.payloadLength();
      auto buffer = HalMemory::allocatePsram(length + 4);
      if (!buffer) {
        writeLine("ERR:low_memory\n");
        return Event::None;
      }
      if (!serialLogGate.claimFrame()) return Event::None;
      progress = {std::move(buffer), length, 0, millis()};
      if (!writeClaimed("READY\n")) {
        finishProgress();
        return Event::None;
      }
      return Event::Activity;
    }
    case Command::BadProgressLength:
      writeLine("ERR:sync_size\n");
      return Event::None;
    case Command::RenameSource:
      if (!home) {
        decoder.drain(millis());
        writeLine("ERR:not_on_home\n");
        return Event::None;
      }
      renameSource = directoryPath(decoder.path(), false, protectedpaths::PathAccess::Remove, true);
      return Event::Activity;
    case Command::Rename: {
      std::string from;
      from.swap(renameSource);
      const char* error = home ? renameBook(std::move(from), decoder.path()) : "ERR:not_on_home\n";
      writeLine(error ? error : "OK\n");
      return error ? Event::None : Event::BookMoved;
    }
    case Command::Read: {
      if (!home) {
        writeLine("ERR:not_on_home\n");
        return Event::None;
      }
      const auto path = directoryPath(decoder.path(), false, protectedpaths::PathAccess::Read, true);
      if (path.empty() || path == "/") {
        writeLine("ERR:protected_path\n");
        return Event::None;
      }
      download = makeUniqueNoThrow<Download>();
      const char* error = download ? download->begin(path) : "ERR:oom\n";
      if (error) {
        download.reset();
        writeLine(error);
        return Event::None;
      }
      return Event::Activity;
    }
    case Command::Write: {
      auto path = directoryPath(decoder.path(), false, protectedpaths::PathAccess::Write, true);
      const char* error = "ERR:not_on_home\n";
      if (home && path.empty()) error = "ERR:protected_path\n";
      if (home && !path.empty()) {
        upload = makeUniqueNoThrow<Upload>();
        error = upload ? upload->begin(std::move(path), decoder.fileSize()) : "ERR:oom\n";
      }
      if (error || !writeLine("READY\n")) {
        if (upload) upload->cancel();
        upload.reset();
        decoder.drain(millis());
        if (error) writeLine(error);
        return Event::None;
      }
      lastReport = lastUploadByte = millis();
      verifying = false;
      return Event::Activity;
    }
    case Command::MakeDirectory:
    case Command::List:
      if (!home) {
        writeLine("ERR:not_on_home\n");
        return Event::None;
      }
      beginDirectory(decoder.path(), command == Command::MakeDirectory);
      return listing ? Event::Activity : Event::None;
    case Command::Screenshot:
      return Event::Screenshot;
    case Command::Unknown:
      writeLine("ERR:unknown_cmd\n");
      break;
    case Command::BadLength:
      writeLine("ERR:path_too_long\n");
      break;
    case Command::BadPath:
      writeLine("ERR:protected_path\n");
      break;
    case Command::Timeout:
      writeLine("ERR:cmd\n");
      break;
    case Command::None:
      break;
  }
  return Event::None;
}
}  // namespace

void reset() {
  resetProgressBooks();
  finishProgress();
  std::string{}.swap(renameSource);
  download.reset();
  if (truncatedFrame) serialLogGate.releaseFrame();
  truncatedFrame = false;
  listing.reset();
  upload.reset();
  decoder.reset();
}

void cancelBeforeRawDrive() {
  if (upload) upload->cancel();
  reset();
}

Event poll(bool home, bool reader, GfxRenderer& renderer) {
  expireProgressBooks(home);
  if (!logSerial && !logSerial.available()) {
    if (upload) upload->cancel();
    reset();
    return Event::None;
  }
  if (!home && !renameSource.empty()) {
    std::string{}.swap(renameSource);
    decoder.drain(millis());
    writeLine("ERR:not_on_home\n");
  }
  if (progress.bytes) return pollProgress(home, renderer);
  if (download) {
    const auto step = home && logSerial ? download->pump() : Download::Step::Failed;
    if (step == Download::Step::Pending) return Event::Activity;
    if (step == Download::Step::Failed && logSerial) {
      download->ownsFrame = false;
      truncatedFrame = true;
    }
    download.reset();
    return step == Download::Step::Complete ? Event::Activity : Event::None;
  }
  if (truncatedFrame) {
    if (!logSerial.available()) return Event::None;
    reset();
  }
  if (upload) {
    const auto fail = [](const char* reason) {
      if (logSerial) writeLine(reason);
      upload->cancel();
      upload.reset();
      decoder.drain(millis());
      return Event::None;
    };
    if (!home || !logSerial) return fail("ERR:not_on_home\n");
    if (verifying) {
      const auto step = upload->verify();
      if (step == Upload::Step::Error) return fail(upload->error);
      if (step == Upload::Step::Ack) {
        verifying = false;
        if (!writeLine("\x06")) return fail("ERR:write\n");
        lastUploadByte = millis();
      } else if (uint32_t(millis() - lastReport) >= 1000) {
        if (!writeLine("BUSY:write:" + std::to_string(upload->verifiedBytes()) + "\n")) return fail("ERR:write\n");
        lastReport = millis();
      }
      return Event::Activity;
    }
    if (uint32_t(millis() - lastUploadByte) > 45000) return fail("ERR:timeout\n");
    for (int i = 0; i < 256 && logSerial.available(); ++i) {
      const int byte = logSerial.read();
      if (byte < 0) break;
      lastUploadByte = millis();
      const auto step = upload->receive(static_cast<uint8_t>(byte));
      if (step == Upload::Step::Error) return fail(upload->error);
      if (step == Upload::Step::Ack) {
        if (!writeLine("\x06")) return fail("ERR:write\n");
        break;
      }
      if (step == Upload::Step::Verify) {
        verifying = true;
        break;
      }
      if (step == Upload::Step::Saved) {
        upload.reset();
        writeLine("OK\n");
        break;
      }
    }
    return Event::Activity;
  }
  if (listing) {
    if (!home || listing->showHidden != bool(SETTINGS.showHiddenFiles)) {
      listing.reset();
      writeLine("ERR:not_on_home\n");
      return Event::None;
    }
    for (int i = 0; i < 32; ++i) {
      const auto result = listing->scan.step();
      if (result == wirecheck::ScanResult::Pending) continue;
      const char* response = "ERR:list_failed\n";
      if (result == wirecheck::ScanResult::Complete) {
        if (listing->expectedDirectory.empty())
          response = "END\n";
        else
          response = listing->found ? "OK\n" : "ERR:mkdir_not_visible\n";
      }
      listing.reset();
      writeLine(response);
      break;
    }
    return Event::Activity;
  }
  const auto expired = decoder.expire(millis());
  if (expired != Command::None) return dispatch(expired, home, reader);
  for (int i = 0; i < 64 && logSerial.available(); ++i) {
    const int byte = logSerial.read();
    if (byte < 0) break;
    const auto command = decoder.feed(static_cast<uint8_t>(byte), millis());
    if (command != Command::None) return dispatch(command, home, reader);
  }
  return Event::None;
}
}  // namespace usbserial
