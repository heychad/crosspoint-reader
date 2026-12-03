#pragma once

#include <cstddef>
#include <cstdint>

// Decoder adapted from CrossInk v2.0.0, src/activities/reader/ProgressRecord.h.
namespace progress_record {

constexpr size_t RECORD_BYTES = 20;
inline constexpr char PREVIOUS_SUFFIX[] = ".prev";
constexpr uint8_t RECORD_MARKER = 0xC5;
constexpr uint8_t FLAG_HAS_VISIBLE_TEXT_OFFSET = 0x01;

struct Fields {
  uint16_t spineIndex = 0;
  uint16_t pageNumber = 0;
  uint16_t pageCount = 0;
  bool hasPageCount = false;
  uint32_t visibleTextOffset = 0;
  bool hasVisibleTextOffset = false;
};

enum class SlotKind : uint8_t { Invalid, Legacy, Versioned };

struct Slot {
  SlotKind kind = SlotKind::Invalid;
  uint32_t seq = 0;
  Fields fields;
};

inline uint32_t crc32(const uint8_t* data, const size_t length) {
  // Bitwise CRC-32 (IEEE): 16 bytes per save, so a table would only cost flash.
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

inline uint16_t readU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t readU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
// `data` holds the first min(fileSize, RECORD_BYTES) bytes of the file.
inline Slot decode(const uint8_t* data, const size_t fileSize) {
  Slot slot;
  if (fileSize == RECORD_BYTES) {
    if (data[10] != RECORD_MARKER || (data[11] & ~FLAG_HAS_VISIBLE_TEXT_OFFSET) != 0 ||
        readU32(data + 16) != crc32(data, 16))
      return slot;
    slot.kind = SlotKind::Versioned;
    slot.seq = readU32(data + 12);
    slot.fields.hasPageCount = true;
    slot.fields.hasVisibleTextOffset = (data[11] & FLAG_HAS_VISIBLE_TEXT_OFFSET) != 0;
  } else if (fileSize == 4 || fileSize == 6 || fileSize == 10) {
    slot.kind = SlotKind::Legacy;
    slot.fields.hasPageCount = fileSize >= 6;
    slot.fields.hasVisibleTextOffset = fileSize == 10;
  } else {
    return slot;
  }
  slot.fields.spineIndex = readU16(data + 0);
  slot.fields.pageNumber = readU16(data + 2);
  if (slot.fields.hasPageCount) slot.fields.pageCount = readU16(data + 4);
  if (slot.fields.hasVisibleTextOffset) slot.fields.visibleTextOffset = readU32(data + 6);
  return slot;
}

// Sequence numbers are compared modulo 2^32, so wrap-around never flips the order.
inline bool seqNewer(const uint32_t a, const uint32_t b) { return static_cast<int32_t>(a - b) > 0; }

inline bool sameFields(const Fields& a, const Fields& b) {
  return a.spineIndex == b.spineIndex && a.pageNumber == b.pageNumber && a.hasPageCount == b.hasPageCount &&
         (!a.hasPageCount || a.pageCount == b.pageCount) && a.hasVisibleTextOffset == b.hasVisibleTextOffset &&
         (!a.hasVisibleTextOffset || a.visibleTextOffset == b.visibleTextOffset);
}

}  // namespace progress_record
