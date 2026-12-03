#include "ProgressFile.h"

#include <HalStorage.h>
#include <Logging.h>

#include "ProgressRecord.h"

namespace ProgressFile {
namespace {

struct ProgressSave {
  const std::string& cache;
  const uint8_t* data;
  size_t size;
  bool retainPrevious;
};

bool canReuseTemp(const std::string& temp, const std::string& final, bool retainPrevious) {
  using Status = HalStorage::PathStatus;
  if (!Storage.settingsSingleClusterEligible(temp.c_str())) return false;
  const std::string backup = final + ".bak";
  const std::string previous = final + progress_record::PREVIOUS_SUFFIX;
  const std::string* paths[] = {&final, &backup, retainPrevious ? &previous : nullptr};
  for (const auto* path : paths) {
    if (!path) continue;
    const auto status = Storage.lookupPath(path->c_str());
    if (status == Status::Failed ||
        (status == Status::Present && !Storage.distinctMoveChains(temp.c_str(), path->c_str())))
      return false;
  }
  return true;
}

// Rotating the primary keeps its original bytes and its native format. A
// failed rename may leave two names for one chain. Preserve both when unsure.
bool preservePrimary(const std::string& primary, const std::string& stage) {
  using Status = HalStorage::PathStatus;
  const auto current = Storage.lookupPath(primary.c_str());
  if (current == Status::Missing) return true;
  if (current == Status::Failed || !Storage.settingsSingleClusterEligible(primary.c_str()) ||
      !Storage.distinctMoveChains(primary.c_str(), stage.c_str()))
    return false;

  const std::string previous = primary + progress_record::PREVIOUS_SUFFIX;
  const std::string backup = primary + ".bak";
  const auto previousState = Storage.lookupPath(previous.c_str());
  const auto backupState = Storage.lookupPath(backup.c_str());
  if (previousState == Status::Failed || backupState == Status::Failed) return false;
  if (backupState == Status::Present && !Storage.distinctMoveChains(primary.c_str(), backup.c_str())) return false;
  if (previousState == Status::Present) {
    // A damaged primary never displaces a readable recovery file.
    auto file = Storage.openChecked(primary.c_str(), O_RDONLY);
    if (!file) return false;
    const auto size = file.fileSize64();
    uint8_t bytes[progress_record::RECORD_BYTES];
    const bool read = size <= sizeof(bytes) && file.read(bytes, size) == static_cast<int>(size);
    const bool healthy = !file.hasError();
    if (!file.close() || !read || !healthy || !Storage.settingsSingleClusterEligible(previous.c_str()) ||
        !Storage.distinctMoveChains(primary.c_str(), previous.c_str()) ||
        !Storage.distinctMoveChains(stage.c_str(), previous.c_str()) ||
        (backupState == Status::Present && !Storage.distinctMoveChains(backup.c_str(), previous.c_str())))
      return false;
    if (progress_record::decode(bytes, size).kind == progress_record::SlotKind::Invalid) return false;
    if (!Storage.remove(previous.c_str()) || Storage.lookupPath(previous.c_str()) != Status::Missing) return false;
  }
  return Storage.rename(primary.c_str(), previous.c_str()) && Storage.lookupPath(primary.c_str()) == Status::Missing &&
         Storage.distinctMoveChains(previous.c_str(), stage.c_str());
}

bool writeLocked(void* context) {
  const auto& save = *static_cast<ProgressSave*>(context);
  const std::string final = save.cache + "/progress.bin";
  const std::string temp = final + ".tmp";
  // Opening without truncation keeps an interrupted rename's shared clusters intact.
  auto f = Storage.openChecked(temp.c_str(), O_WRONLY | O_CREAT);
  if (!f) {
    LOG_ERR("PRG", "Could not open staged progress file");
    return false;
  }
  if (!f.isUnallocatedEmpty()) {
    const auto stagedSize = f.fileSize64();
    if (!f.close() || stagedSize == 0 || stagedSize > 10 || !canReuseTemp(temp, final, save.retainPrevious)) {
      LOG_ERR("PRG", "Could not verify the existing staged progress file");
      return false;
    }
    f = Storage.openChecked(temp.c_str(), O_WRONLY | O_TRUNC);
    if (!f) return false;
  }
  const size_t written = f.write(save.data, save.size);
  if (written != save.size) {
    LOG_ERR("PRG", "Short staged progress write: %u of %u bytes", static_cast<unsigned>(written),
            static_cast<unsigned>(save.size));
    return false;
  }
  const bool synced = f.sync();
  const bool healthy = !f.hasError();
  const bool closed = f.close();
  if (!synced || !healthy || !closed) {
    LOG_ERR("PRG", "Could not finish staging progress");
    return false;
  }
  if (save.retainPrevious) {
    if (!preservePrimary(final, temp)) {
      LOG_ERR("PRG", "Could not preserve the last EPUB position");
      return false;
    }
  } else {
    Storage.remove(final.c_str());
  }
  if (!Storage.rename(temp.c_str(), final.c_str())) {
    LOG_ERR("PRG", "Failed to publish staged progress");
    return false;
  }
  return true;
}

}  // namespace

bool writeAtomic(const std::string& cache, const uint8_t* data, size_t size) {
  ProgressSave save{cache, data, size, false};
  return Storage.withStorageLock(writeLocked, &save);
}

bool writeEpubAtomic(const std::string& cache, const uint8_t* data, size_t size) {
  ProgressSave save{cache, data, size, true};
  return Storage.withStorageLock(writeLocked, &save);
}
}  // namespace ProgressFile
