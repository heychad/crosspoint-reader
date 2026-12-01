#pragma once
#include <HalStorage.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace FsHelpers {
inline bool hasEpubExtension(const std::string& path) { return path.ends_with(".epub"); }
}  // namespace FsHelpers
enum class DocumentMatchMethod { FILENAME, BINARY };
struct TestKoSettings {
  DocumentMatchMethod method = DocumentMatchMethod::BINARY;
  bool metadata = false;
  auto getMatchMethod() const { return method; }
  bool supportsRichProgress() const { return true; }
  bool getSendMetadata() const { return metadata; }
};
inline TestKoSettings KOREADER_STORE;
struct KOReaderDocumentId {
  static std::string calculate(const std::string&) { return "binary-book-id"; }
  static std::string calculateFromFilename(const std::string&) { return "filename-book-id"; }
};
inline int esp_efuse_mac_get_default(uint8_t* mac) {
  for (uint8_t i = 0; i < 6; ++i) mac[i] = i;
  return 0;
}
inline int utf8SafeTruncateBuffer(const char*, int length) { return length; }
struct Epub {
  Epub(const std::string&, const char*) {}
  static std::string cachePathForFilePath(const std::string&, const char*) { return "/Library/cache"; }
  bool load(bool build, bool skipCss) { return !build && skipCss; }
  int getSpineItemsCount() const { return 5; }
  std::string getTitle() const { return "Test book"; }
  std::string getAuthor() const { return "Author"; }
};
struct CrossPointPosition {
  int spineIndex, pageNumber, totalPages;
  uint32_t visibleTextOffset;
  bool hasVisibleTextOffset;
};
struct ProgressMapper {
  static inline bool changeCard = false;
  struct Position {
    std::string xpath;
    float percentage;
    bool structuralXPath;
  };
  static Position toSavedProgress(const std::shared_ptr<Epub>&, const CrossPointPosition& p) {
    if (changeCard) ++Storage.generation;
    return {"/body/p/text()." + std::to_string(p.visibleTextOffset), float(p.pageNumber) / p.totalPages, true};
  }
};
struct SplitChapterPositions {
  enum class State { Original, Split, Unavailable };
  static State mapForFilename(const Epub&, bool, std::string& path) {
    path = "/original" + path;
    return State::Split;
  }
};
