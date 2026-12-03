#include "EpubSavedPosition.h"

#include <HalStorage.h>

namespace epubposition {
namespace {
enum class Read { Missing, Complete, BadChecksumRecord, Failed };

Read readSlot(const std::string& path, progress_record::Slot& slot) {
  auto file = Storage.openChecked(path.c_str(), O_RDONLY);
  if (!file) return Storage.lookupPath(path.c_str()) == HalStorage::PathStatus::Missing ? Read::Missing : Read::Failed;
  const auto size = file.fileSize64();
  uint8_t bytes[progress_record::RECORD_BYTES];
  const bool supported = !file.isDirectory() && (size == 4 || size == 6 || size == 10 || size == sizeof(bytes));
  const bool read = !supported || file.read(bytes, size) == static_cast<int>(size);
  const bool healthy = !file.hasError();
  if (!file.close() || !read || !healthy) return Read::Failed;
  if (supported) slot = progress_record::decode(bytes, size);
  if (supported && size == sizeof(bytes) && slot.kind == progress_record::SlotKind::Invalid)
    return Read::BadChecksumRecord;
  return Read::Complete;
}

Result loadLocked(const std::string& cache, progress_record::Fields& position) {
  using Kind = progress_record::SlotKind;
  std::string path = cache + "/progress.bin";
  const std::string backupPath = path + ".bak";
  progress_record::Slot primary, backup;
  auto first = readSlot(path, primary);
  if (first == Read::Failed) return Result::Unavailable;
  if (primary.kind == Kind::Invalid) {
    const std::string previous = path + progress_record::PREVIOUS_SUFFIX;
    progress_record::Slot prior;
    const auto priorRead = readSlot(previous, prior);
    if (priorRead == Read::Failed) return Result::Unavailable;
    if (prior.kind != Kind::Invalid) {
      primary = prior;
      first = priorRead;
      path = previous;
    } else if (priorRead != Read::Missing && first == Read::Missing) {
      first = priorRead;
    }
  }
  // A native position takes precedence over an older CrossInk backup.
  if (primary.kind == Kind::Legacy) {
    position = primary.fields;
    return Result::Loaded;
  }
  const auto second = readSlot(backupPath, backup);
  if (second == Read::Failed) return Result::Unavailable;
  // A later native save replaces the primary entry. An aliased CrossInk backup would lose its clusters too.
  if (first != Read::Missing && second != Read::Missing &&
      (primary.kind == Kind::Versioned || backup.kind == Kind::Versioned) &&
      !Storage.distinctMoveChains(path.c_str(), backupPath.c_str()))
    return Result::Unavailable;
  if (primary.kind == Kind::Versioned && backup.kind == Kind::Versioned) {
    const uint32_t delta = backup.seq - primary.seq;
    if ((delta == 0 || delta == 0x80000000u) && !progress_record::sameFields(primary.fields, backup.fields))
      return Result::Unavailable;
    position = progress_record::seqNewer(backup.seq, primary.seq) ? backup.fields : primary.fields;
    return Result::Loaded;
  }
  if (primary.kind == Kind::Versioned || backup.kind == Kind::Versioned) {
    position = primary.kind == Kind::Versioned ? primary.fields : backup.fields;
    return Result::Loaded;
  }
  // A plain .bak can be an independent user backup. Only adopt a checksummed backup automatically.
  return first == Read::Missing && second != Read::BadChecksumRecord ? Result::Missing : Result::Unavailable;
}
}  // namespace

Result load(const std::string& cache, progress_record::Fields& position) {
  struct Request {
    const std::string& cache;
    progress_record::Fields& position;
    Result result;
  } request{cache, position, Result::Unavailable};
  const bool ok = Storage.withStorageLock(
      [](void* context) {
        auto& req = *static_cast<Request*>(context);
        req.result = loadLocked(req.cache, req.position);
        return true;
      },
      &request);
  return ok ? request.result : Result::Unavailable;
}
}  // namespace epubposition
