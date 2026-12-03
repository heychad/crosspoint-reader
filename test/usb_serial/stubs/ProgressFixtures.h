#pragma once
#include <CrossPointPosition.h>
#include <HalStorage.h>
#include <KOReaderSyncClient.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace FsHelpers {
inline bool hasEpubExtension(const std::string& path) { return path.ends_with(".epub"); }
inline bool hasXtcExtension(const std::string& path) { return path.ends_with(".xtc"); }
}  // namespace FsHelpers
enum class DocumentMatchMethod { FILENAME, BINARY };
enum class KOReaderSyncBehavior { SMART, ASK };
struct TestKoSettings {
  KOReaderSyncBehavior behavior = KOReaderSyncBehavior::SMART;
  auto getSyncBehavior() const { return behavior; }
  DocumentMatchMethod method = DocumentMatchMethod::BINARY;
  bool metadata = false;
  auto getMatchMethod() const { return method; }
  bool supportsRichProgress() const { return true; }
  bool getSendMetadata() const { return metadata; }
};
inline TestKoSettings KOREADER_STORE;
inline int esp_efuse_mac_get_default(uint8_t* mac) {
  for (uint8_t i = 0; i < 6; ++i) mac[i] = i;
  return 0;
}
inline int utf8SafeTruncateBuffer(const char*, int length) { return length; }
struct Epub {
  Epub(const std::string& path, const char* root) : cache(cachePathForFilePath(path, root)) {}
  std::string cache;
  const std::string& getCachePath() const { return cache; }
  static std::string cachePathForFilePath(const std::string& p, const char* root) {
    return std::string(root) + "/epub_" + std::to_string(std::hash<std::string>{}(p));
  }
  static inline bool requireIndex = false;
  static inline bool changeCardAtLoad = false;
  bool load(bool build, bool skipCss) {
    if (changeCardAtLoad) ++Storage.generation;
    return !build && skipCss && (!requireIndex || Storage.files.contains(cache + "/book.bin"));
  }
  bool buildMissingMetadata() {
    if (Storage.files.contains(cache + "/spine.bin.tmp")) return false;
    Storage.files.emplace(cache + "/book.bin", "generated");
    ++Storage.generation;
    return true;
  }
  size_t getBookSize() const { return 1024; }
  int getSpineItemsCount() const { return 5; }
  std::string getTitle() const { return "Test book"; }
  std::string getAuthor() const { return "Author"; }
};
class GfxRenderer {
 public:
  struct FrameBufferLoan {
    explicit FrameBufferLoan(GfxRenderer&) {}
  };
};
inline GfxRenderer fixtureRenderer;
struct SavedProgressPosition {
  std::string xpath;
  float percentage;
  bool structuralXPath = false;
};
struct ProgressMapper {
  static inline bool changeCard = false;
  static inline int mappedPage = 2;
  static inline uint32_t mappedOffset = 25;
  static inline int comparisons = 0;
  static CrossPointPosition toCrossPoint(const std::shared_ptr<Epub>&, const SavedProgressPosition& location,
                                         GfxRenderer&, int, int) {
    ++comparisons;
    if (changeCard) ++Storage.generation;
    return {1, mappedPage, 8, mappedOffset, location.xpath.starts_with("/body/")};
  }
  static std::optional<CrossPointPosition> fromRichPosition(const std::shared_ptr<Epub>&,
                                                            const KOReaderRichPosition& rich, GfxRenderer&, bool) {
    if (rich.spineIndex >= 5) return {};
    return CrossPointPosition{rich.spineIndex, rich.pageNumber, rich.totalPages};
  }
  static SavedProgressPosition toSavedProgress(const std::shared_ptr<Epub>&, const CrossPointPosition& p) {
    if (changeCard) ++Storage.generation;
    return {"/body/p/text()." + std::to_string(p.visibleTextOffset), float(p.pageNumber) / p.totalPages, true};
  }
};
struct SplitChapterPositions {
  enum class State { Original, Split, Unavailable };
  State load(const Epub&) { return State::Split; }
  bool toSplit(std::string& path) const {
    if (!path.starts_with("/original/")) return false;
    path.erase(0, 9);
    return true;
  }
  static State mapForFilename(const Epub&, bool, std::string& path) {
    path = "/original" + path;
    return State::Split;
  }
};
