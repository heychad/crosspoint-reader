#include <CredentialIntegrity.h>
#include <ExFatLib/ExFatFormatter.h>
#include <FatLib/FatFormatter.h>
#include <HalStorage.h>
#include <common/FsBlockDeviceInterface.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "PluginOutbox.h"

bool monitorFault = false;
#include "Disk.h"

constexpr char QUEUE[] = "/plugins/reader/events.jsonl";
constexpr char BACKUP[] = "/plugins/reader/events.jsonl.bak";
constexpr char MARKER[] = "/.crosspoint/6CE1A6A8.EQM";
constexpr char PREVIOUS[] = "/.crosspoint/6CE1A6A8.EQD";
const std::string first = "{\"id\":\"a\"}\n", second = "{\"id\":\"b\"}\n", third = "{\"id\":\"c\"}\n";

void put(const char* name, const std::string& value) {
  auto f = Storage.openChecked(name, O_CREAT | O_TRUNC | O_WRONLY);
  assert(f && f.write(value.data(), value.size()) == value.size() && f.sync() && f.close());
}

size_t drainSnapshot(const std::string& raw, std::vector<std::string>& handled) {
  size_t budget = 8;
  int mf = 0, token = 0, config = 0, renderer = 0;
  auto deliverLine = [&](int, const std::string& line, int, int, int) {
    handled.push_back(line);
    return true;  // Delivery and the malformed-line drop both acknowledge the record.
  };
#include "DrainCursor.inc"
  return pos;
}

void exercise(bool exfat) {
  Disk disk;
  uint8_t scratch[512];
  if (exfat) {
    ExFatFormatter format;
    assert(format.format(&disk, scratch));
  } else {
    FatFormatter format;
    assert(format.format(&disk, scratch));
  }
  FsVolume volume;
  assert(volume.begin(&disk));
  Storage.attach(volume);
  assert(Storage.mkdir("/plugins/reader", true));
  assert(Storage.mkdir("/.crosspoint", true));
  constexpr char owner[] = "/plugins/q23231427aa790d/events.jsonl";
  constexpr char other[] = "/plugins/q87ebb565d3c417/events.jsonl";
  static_assert(credential_integrity::crc32(owner) == credential_integrity::crc32(other));
  assert(Storage.mkdir("/plugins/q23231427aa790d") && Storage.mkdir("/plugins/q87ebb565d3c417"));
  put(owner, first);
  put(other, second);
  char collisionHeader[96];
  std::snprintf(collisionHeader, sizeof(collisionHeader), "Q1 %08lX %s\n",
                static_cast<unsigned long>(credential_integrity::crc32(first)), owner);
  put("/.crosspoint/D792A7BA.EQD", collisionHeader + first);
  put("/.crosspoint/D792A7BA.EQM", "");
  assert(pluginoutbox::append(other, third));
  std::string collisionQueue;
  assert(pluginoutbox::read(other, collisionQueue) && collisionQueue == second + third);
  assert(!pluginoutbox::acknowledge(other, collisionQueue, second.size()));
  assert(pluginoutbox::read(owner, collisionQueue) && collisionQueue == first);
  assert(pluginoutbox::acknowledge(other, second + third, second.size()));
  for (const auto& finalLine : {std::string("{\"id\":\"z\"}"), std::string("{\"id\":")}) {
    const auto snapshot = first + finalLine;
    put(QUEUE, snapshot);
    std::vector<std::string> handled;
    const auto consumed = drainSnapshot(snapshot, handled);
    assert(consumed == snapshot.size() && handled.size() == 2 && handled.back() == finalLine);
    assert(pluginoutbox::acknowledge(QUEUE, snapshot, consumed));
    std::string replay;
    assert(!pluginoutbox::read(QUEUE, replay));
  }
  put(BACKUP, "keep");
  assert(pluginoutbox::append(QUEUE, first));
  assert(pluginoutbox::append(QUEUE, second));
  std::string raw;
  assert(pluginoutbox::read(QUEUE, raw) && raw == first + second);
  assert(pluginoutbox::append(QUEUE, third));
  assert(!pluginoutbox::acknowledge(QUEUE, raw, first.size()));
  assert(!pluginoutbox::acknowledge(QUEUE, raw, raw.size()));
  assert(pluginoutbox::read(QUEUE, raw) && raw == first + second + third);
  assert(pluginoutbox::acknowledge(QUEUE, raw, first.size()));
  assert(pluginoutbox::read(QUEUE, raw) && raw == second + third);

  // Reboot with a verified rollback copy and a missing, partial, or complete primary.
  for (const std::string partial : {std::string(), std::string("{"), third}) {
    char header[96];
    std::snprintf(header, sizeof(header), "Q1 %08lX %s\n",
                  static_cast<unsigned long>(credential_integrity::crc32(second + third)), QUEUE);
    put(PREVIOUS, header + second + third);
    put(MARKER, "");
    assert(Storage.remove(QUEUE));
    if (!partial.empty()) put(QUEUE, partial);
    volume.end();
    assert(volume.begin(&disk));
    Storage.attach(volume);
    assert(pluginoutbox::append(QUEUE, first));
    assert(pluginoutbox::read(QUEUE, raw) && raw == second + third + first);
    assert(!Storage.exists(PREVIOUS));
    assert(pluginoutbox::acknowledge(QUEUE, raw, raw.size()));
    assert(!Storage.exists(QUEUE));
    assert(pluginoutbox::append(QUEUE, second));
    assert(pluginoutbox::append(QUEUE, third));
  }
  assert(Storage.readFileToString("TEST", BACKUP, 32, raw) && raw == "keep");
  volume.end();
  assert(volume.begin(&disk));
  Storage.attach(volume);
  assert(pluginoutbox::acknowledge(QUEUE, second + third, second.size() + third.size()));
  // Several sectors exercise first publication and remainder truncation.
  const std::string bulkLine = std::string("{\"text\":\"") + std::string(438, 'b') + "\"}\n";
  const std::string keep = bulkLine + bulkLine + third;
  for (const auto& line : {first, bulkLine, bulkLine, third}) assert(pluginoutbox::append(QUEUE, line));
  volume.end();
  const Disk baseline = disk;
  unsigned interrupted = 0, damaged = 0;
  for (const int tornAfter : {-1, 1, 128, 256, 511}) {
    for (int fault = 0; fault < 128; ++fault) {
      disk = baseline;
      assert(volume.begin(&disk));
      Storage.attach(volume);
      disk.writes = 0;
      disk.failAt = fault;
      disk.failStop = true;
      disk.tornAfter = tornAfter;
      pluginoutbox::acknowledge(QUEUE, first + keep, first.size());
      volume.end();
      if (!disk.injected) break;
      ++interrupted;
      disk.dead = false;
      disk.failAt = -1;
      assert(volume.begin(&disk));
      Storage.attach(volume);
      const auto queueStatus = Storage.lookupPath(QUEUE);
      const auto markerStatus = Storage.lookupPath(MARKER);
      const auto dataStatus = Storage.lookupPath(PREVIOUS);
      const bool resumed = pluginoutbox::append(QUEUE, first);
      const bool readable = pluginoutbox::read(QUEUE, raw);
      if (!resumed || !readable) {
        // A torn directory entry can make even an exact lookup indeterminate.
        // Whole-sector failures must recover. On physical metadata damage the pending bytes must survive.
        const bool directoryDamaged = queueStatus == HalStorage::PathStatus::Failed ||
                                      markerStatus == HalStorage::PathStatus::Failed ||
                                      dataStatus == HalStorage::PathStatus::Failed;
        std::string primary, journal;
        const bool hasPrimary =
            Storage.readFileToString("TEST", QUEUE, 4608, primary) && (primary == keep || primary == first + keep);
        const bool hasJournal =
            Storage.readFileToString("TEST", PREVIOUS, 4704, journal) && journal.ends_with("\n" + first + keep);
        if (tornAfter < 0 || !directoryDamaged || resumed || readable || (!hasPrimary && !hasJournal)) {
          std::fprintf(stderr, "%s fault %d torn=%d append=%d read=%d queue=%d marker=%d data=%d preserved=%d/%d\n",
                       exfat ? "exFAT" : "FAT", fault, tornAfter, resumed, readable, static_cast<int>(queueStatus),
                       static_cast<int>(markerStatus), static_cast<int>(dataStatus), hasPrimary, hasJournal);
          std::abort();
        }
        ++damaged;
      } else {
        assert(raw == keep + first || raw == first + keep + first);
      }
      assert(Storage.readFileToString("TEST", BACKUP, 32, raw) && raw == "keep");
      volume.end();
    }
  }
  assert(interrupted > 0);
  std::printf("%s: %u recovered, %u stopped on torn metadata with pending bytes intact.\n", exfat ? "exFAT" : "FAT",
              interrupted - damaged, damaged);
}

int main() {
  exercise(false);
  exercise(true);
  std::puts("FAT and exFAT preserved pending events, concurrent appends, and independent backups.");
}
