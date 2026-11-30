#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

// CrossInk x-locations v1 reference units. No layout or progress cache is written.
class ReferencePageMap {
 public:
  static constexpr size_t MAX_SPINE_ENTRIES = 1024;
  static constexpr size_t MAX_MANIFEST_BYTES = 64 * 1024;

  struct Target {
    int spineIndex;
    uint32_t unitOffset;
    uint32_t unitCount;
    bool characters;
  };
  struct Position {
    int spineIndex;
    float fraction;
  };

  void clear();
  bool resolve(int spineIndex, float spineProgress, uint32_t& page, uint32_t& pages) const;
  uint32_t pageCount() const { return valid ? pages : 0; }
  std::optional<Target> target(uint32_t page) const;
  std::optional<Position> targetPercent(uint8_t percent) const;

 private:
  friend class ReferencePageParser;
  struct Range {
    uint32_t wordStart = 0;
    uint32_t wordCount = 0;
    uint32_t characterStart = 0;
    uint32_t characterCount = 0;
  };
  std::unique_ptr<Range[]> ranges;
  size_t spineCount = 0;
  uint32_t totalUnits = 0;
  uint32_t unitsPerPage = 0;
  uint32_t pages = 0;
  bool characters = false;
  bool valid = false;
  std::optional<Target> targetUnit(uint32_t unit) const;
};
