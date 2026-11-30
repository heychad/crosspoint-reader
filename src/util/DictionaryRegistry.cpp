#include "DictionaryRegistry.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <array>
#include <cstring>

#include "StringUtils.h"

namespace DictionaryRegistry {
namespace {

// Dictionaries are looked up in both roots, in order. The hidden variant
// lets users keep the folder out of the file browser (hidden by default,
// see FileBrowserActivity's showHiddenFiles check).
constexpr const char* DICT_ROOTS[] = {"/dictionaries", "/.dictionaries"};

// Find the single .idx stem inside one dictionary folder. Returns false when
// the folder holds no .idx or more than one distinct stem (ambiguous).
bool findStem(const char* folderPath, std::string& stemOut, bool& readError, DictionaryCancel* cancel = nullptr) {
  auto dir = Storage.open(folderPath);
  if (!dir || !dir.isDirectory()) {
    readError |= Storage.lookupPath(folderPath) != HalStorage::PathStatus::Missing;
    return false;
  }

  dir.rewindDirectory();
  char name[128];
  char foundStem[128];
  foundStem[0] = '\0';
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (DictionaryCancel::poll(cancel)) return false;
    if (!entry.getName(name, sizeof(name))) {
      readError = true;
      return false;
    }
    // Skip macOS metadata files (AppleDouble resource forks)
    if (entry.isDirectory() || strncmp(name, "._", 2) == 0) continue;

    const size_t len = strlen(name);
    if (len <= 4 || strcmp(name + len - 4, ".idx") != 0) continue;

    name[len - 4] = '\0';
    if (foundStem[0] != '\0' && strcmp(foundStem, name) != 0) {
      LOG_DBG("DREG", "Skipping %s: multiple index stems found", folderPath);
      return false;
    }
    strncpy(foundStem, name, sizeof(foundStem) - 1);
    foundStem[sizeof(foundStem) - 1] = '\0';
  }

  if (dir.hasError()) {
    readError = true;
    return false;
  }
  if (foundStem[0] == '\0') return false;

  // Require dictionary data next to the index, so folders holding only an
  // .idx never surface as selectable dictionaries that fail at lookup time.
  const std::string base = std::string(folderPath) + "/" + foundStem;
  const auto plain = Storage.lookupPath((base + ".dict").c_str());
  if (plain != HalStorage::PathStatus::Present) {
    const auto compressed = Storage.lookupPath((base + ".dict.dz").c_str());
    if (compressed == HalStorage::PathStatus::Present) {
      stemOut = foundStem;
      return true;
    }
    readError |= plain == HalStorage::PathStatus::Failed || compressed == HalStorage::PathStatus::Failed;
    LOG_DBG("DREG", "Skipping %s: no .dict or .dict.dz", folderPath);
    return false;
  }

  stemOut = foundStem;
  return true;
}

}  // namespace

void discover(std::vector<DictionaryEntry>& out) {
  out.clear();
  out.reserve(8);
  bool readError = false;

  for (const char* dictRoot : DICT_ROOTS) {
    auto rootDir = Storage.open(dictRoot);
    if (!rootDir || !rootDir.isDirectory()) {
      LOG_DBG("DREG", "No %s directory on SD card", dictRoot);
      continue;
    }

    rootDir.rewindDirectory();
    char name[128];
    for (auto entry = rootDir.openNextFile(); entry; entry = rootDir.openNextFile()) {
      if (!entry.getName(name, sizeof(name))) continue;
      if (!entry.isDirectory() || name[0] == '.') continue;

      std::string folderPath = std::string(dictRoot) + "/" + name;
      std::string stem;
      if (!findStem(folderPath.c_str(), stem, readError)) continue;

      DictionaryEntry e;
      e.name = name;
      e.stem = std::move(stem);
      out.push_back(std::move(e));
      LOG_DBG("DREG", "Found dictionary: %s", name);
    }
  }

  // Case-insensitive sort by folder name (matches FileBrowserActivity ordering).
  std::sort(out.begin(), out.end(), [](const DictionaryEntry& a, const DictionaryEntry& b) {
    return StringUtils::asciiCaseCmp(a.name.c_str(), b.name.c_str()) < 0;
  });
}

bool resolveBasePath(const char* folderName, std::string& basePathOut) {
  if (!folderName || folderName[0] == '\0') return false;
  // folderName is persisted in the settings JSON: reject separators and dot
  // prefixes so a crafted value cannot escape the dictionary roots.
  if (folderName[0] == '.' || strpbrk(folderName, "/\\") != nullptr) return false;

  bool readError = false;
  for (const char* dictRoot : DICT_ROOTS) {
    std::string folderPath = std::string(dictRoot) + "/" + folderName;
    std::string stem;
    if (!findStem(folderPath.c_str(), stem, readError)) {
      if (readError) return false;
      continue;
    }
    basePathOut = folderPath + "/" + stem;
    return true;
  }
  return false;
}

bool isInstalledSource(const std::string& source) {
  // History is editable on the card. Resolve the installed stem before allowing index creation.
  if (source.size() >= 160 || source.find('\\') != std::string::npos) return false;
  for (const char* root : DICT_ROOTS) {
    const size_t start = strlen(root) + 1;
    if (source.compare(0, start - 1, root) != 0 || source.size() <= start || source[start - 1] != '/') continue;
    const auto slash = source.find('/', start);
    if (source[start] == '.' || slash == std::string::npos || slash == start ||
        source.find('/', slash + 1) != std::string::npos)
      return false;
    std::string stem;
    bool error = false;
    return findStem(source.substr(0, slash).c_str(), stem, error) &&
           source.compare(slash + 1, std::string::npos, stem) == 0;
  }
  return false;
}

ScanResult visitFallbacks(std::string primaryPath, bool (*visit)(std::string&&, void*), void* context,
                          DictionaryCancel* cancel) {
  struct Folder {
    char name[128]{};
    unsigned root = 0;
  };
  const auto less = [](const Folder& a, const Folder& b) {
    const int order = StringUtils::asciiCaseCmp(a.name, b.name);
    return order == 0 ? a.root < b.root : order < 0;
  };
  // Keep the next eight names in order. Larger collections need another directory scan,
  // but only the folders actually searched incur index and definition I/O.
  auto batch = makeUniqueNoThrow<std::array<Folder, 8>>();
  if (!batch) {
    LOG_ERR("DREG", "Cannot allocate %u bytes for dictionary scan", static_cast<unsigned>(sizeof(*batch)));
    return ScanResult::LowMemory;
  }
  Folder after;
  bool readError = false;
  for (;;) {
    size_t count = 0;
    for (unsigned root = 0; root < std::size(DICT_ROOTS); ++root) {
      auto dir = Storage.open(DICT_ROOTS[root]);
      if (!dir || !dir.isDirectory()) {
        readError |= Storage.lookupPath(DICT_ROOTS[root]) != HalStorage::PathStatus::Missing;
        continue;
      }
      dir.rewindDirectory();
      for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
        if (DictionaryCancel::poll(cancel)) return ScanResult::Cancelled;
        if (!file.isDirectory()) continue;
        Folder candidate;
        candidate.root = root;
        if (!file.getName(candidate.name, sizeof(candidate.name))) {
          readError = true;
          continue;
        }
        if (!candidate.name[0] || candidate.name[0] == '.' || !less(after, candidate)) continue;
        auto pos = std::lower_bound(batch->begin(), batch->begin() + count, candidate, less);
        if (pos == batch->end() || (pos != batch->begin() + count && !less(candidate, *pos))) continue;
        if (count < batch->size()) ++count;
        std::move_backward(pos, batch->begin() + count - 1, batch->begin() + count);
        *pos = candidate;
      }
      readError |= dir.hasError();
    }
    for (size_t i = 0; i < count; ++i) {
      const auto& folder = (*batch)[i];
      std::string path = std::string(DICT_ROOTS[folder.root]) + "/" + folder.name;
      std::string stem;
      if (DictionaryCancel::poll(cancel)) return ScanResult::Cancelled;
      const bool usable = findStem(path.c_str(), stem, readError, cancel);
      if (DictionaryCancel::poll(cancel)) return ScanResult::Cancelled;
      if (!usable) continue;
      path += "/" + stem;
      if (StringUtils::asciiCaseCmp(path.c_str(), primaryPath.c_str()) != 0 && visit(std::move(path), context))
        return ScanResult::Complete;
    }
    if (count < batch->size()) return readError ? ScanResult::ReadError : ScanResult::Complete;
    after = batch->back();
  }
}

}  // namespace DictionaryRegistry
