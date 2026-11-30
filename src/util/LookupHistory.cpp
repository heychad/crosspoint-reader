#include "LookupHistory.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <array>

// Find the last complete record after an interrupted append. Normally one read
// at EOF is enough. Keep every completed line, including legacy CRLF records.
static bool findAppendOffset(HalFile& file, size_t& offset) {
  offset = file.fileSize();
  if (file.hasError()) return false;
  if (!offset) return true;
  std::array<char, 128> tail;
  size_t end = offset;
  while (end) {
    const size_t count = std::min(end, tail.size());
    end -= count;
    if (!file.seekSet(end) || file.read(tail.data(), count) != static_cast<int>(count)) return false;
    for (size_t i = count; i > 0; --i) {
      if (tail[i - 1] != '\n' && tail[i - 1] != '\r') continue;
      const size_t complete = end + i;
      if (complete != offset && (!file.truncate(complete) || !file.sync())) return false;
      offset = complete;
      return file.seekSet(offset);
    }
  }
  offset = 0;
  return file.truncate(0) && file.sync() && file.seekSet(0);
}

bool lookuphistory::append(const std::string& cachePath, const std::string& word, Status status,
                           const std::string& source) {
  if (cachePath.empty() || word.empty() || word.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
      source.find_first_of("\r\n\t|\0", 0, 5) != std::string::npos)
    return false;
  const auto path = cachePath + "/dictionary_history.txt";
  // CrossInk can leave its previous complete file under .bak during deletion.
  // Recover that file before creating a new history at the original name.
  const auto presence = Storage.lookupPath(path.c_str());
  if (presence == HalStorage::PathStatus::Failed) return false;
  if (presence == HalStorage::PathStatus::Missing) {
    const auto backup = path + ".bak";
    const auto saved = Storage.lookupPath(backup.c_str());
    if (saved == HalStorage::PathStatus::Failed) return false;
    if (saved == HalStorage::PathStatus::Present) {
      auto previous = Storage.openChecked(backup.c_str());
      if (!previous || previous.isDirectory() || !previous.close() || !Storage.rename(backup.c_str(), path.c_str()))
        return false;
    }
  }
  auto file = Storage.openChecked(path.c_str(), O_RDWR | O_CREAT);
  if (!file || file.isDirectory()) return false;
  size_t offset = 0;
  bool saved = findAppendOffset(file, offset);
  if (saved) {
    const char suffix[] = {'|', static_cast<char>(status)};
    saved =
        file.write(word.data(), word.size()) == word.size() && file.write(suffix, sizeof(suffix)) == sizeof(suffix) &&
        (source.empty() || (file.write("\t", 1) == 1 && file.write(source.data(), source.size()) == source.size())) &&
        file.write("\n", 1) == 1 && file.sync();
    if (!saved && (!file.truncate(offset) || !file.sync())) LOG_ERR("LH", "Failed to roll back history append");
  }
  const bool closed = file.close();
  return saved && closed;
}
