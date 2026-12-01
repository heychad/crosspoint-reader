#pragma once

#include <BoundedJsonAllocator.h>
#include <PsramJsonHeap.h>

#include <string>

class Epub;

// A short-lived view of CrossInk v1 source coordinates for filename-matched sync.
class SplitChapterPositions {
 public:
  enum class State { Original, Split, Unavailable };
  SplitChapterPositions() = default;
  SplitChapterPositions(const SplitChapterPositions&) = delete;
  SplitChapterPositions& operator=(const SplitChapterPositions&) = delete;
  static State mapForFilename(const Epub& book, bool structural, std::string& xpath);
  State load(const Epub& book);
  bool toOriginal(std::string& xpath) const;
  bool toSplit(std::string& xpath) const;

 private:
  State parse(const uint8_t* bytes, size_t length, int currentSpines);
  bool translate(std::string& xpath, bool toOriginal) const;
  serialization::BoundedJsonAllocator<128 * 1024, serialization::PsramJsonHeap> allocator;
  JsonDocument document{&allocator};
  State state = State::Unavailable;
};
