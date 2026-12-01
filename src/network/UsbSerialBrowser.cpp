#include "UsbSerialBrowser.h"

#include <Arduino.h>
#include <CheckedStoragePath.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <HiddenItems.h>
#include <Logging.h>
#include <Memory.h>
#include <SerialLogGate.h>
#include <strings.h>

#include <cstdio>
#include <string>
#include <string_view>

#include "CrossPointSettings.h"
#include "ProtectedPaths.h"
#include "UsbSerialCommands.h"
#include "UsbSerialUpload.h"
#include "network/sync/PathDirectoryScan.h"

namespace usbserial {
namespace {
Decoder decoder;
std::unique_ptr<Upload> upload;
uint32_t lastUploadByte = 0, lastReport = 0;
bool verifying = false;

bool writeLine(std::string_view line) {
  if (!serialLogGate.claimFrame()) return false;
  struct Release {
    ~Release() { serialLogGate.releaseFrame(); }
  } release;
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

bool visible(std::string_view name, bool showHidden) {
  if (!checkedStorageComponentUnits(name) || (!showHidden && name.front() == '.')) return false;
  for (const auto* hidden : FsHelpers::HIDDEN_ITEMS)
    if (name.size() == strlen(hidden) && !strncasecmp(name.data(), hidden, name.size())) return false;
  return true;
}

std::string directoryPath(std::string_view raw, bool showHidden, protectedpaths::PathAccess access) {
  if (raw == "/sdcard" || raw.starts_with("/sdcard/")) raw.remove_prefix(7);
  if (!raw.empty() && raw.front() == '/') raw.remove_prefix(1);
  std::string path;
  while (!raw.empty()) {
    const auto slash = raw.find('/');
    const auto name = raw.substr(0, slash);
    if (!name.empty()) {
      if (!visible(name, showHidden)) return {};
      path += '/';
      path.append(name);
    }
    if (slash == raw.npos) break;
    raw.remove_prefix(slash + 1);
  }
  if (path.empty()) path = "/";
  return protectedpaths::isSensitivePath(path.c_str(), access) ? std::string{} : path;
}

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

Event dispatch(Command command, bool home, bool reader) {
#if !defined(FREEINK_DEVICE_X4PRO) || !FREEINK_DEVICE_X4PRO
  if (command == Command::Status || command == Command::List || command == Command::MakeDirectory ||
      command == Command::Write)
    command = Command::Unknown;
#endif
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
    case Command::Write: {
      auto path = directoryPath(decoder.path(), false, protectedpaths::PathAccess::Write);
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
  listing.reset();
  upload.reset();
  decoder.reset();
}

void cancelBeforeRawDrive() {
  if (upload) upload->cancel();
  reset();
}

Event poll(bool home, bool reader) {
  if (!logSerial && !logSerial.available()) {
    if (upload) upload->cancel();
    reset();
    return Event::None;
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
