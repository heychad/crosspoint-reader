#pragma once

#include <Print.h>
#include <StreamingJsonParser.h>

#include <array>
#include <bitset>

#include "ReferencePageMap.h"

// Owned only while reading the optional manifest. The SDK token buffer stays on heap.
class ReferencePageParser final : public Print {
 public:
  ReferencePageParser(ReferencePageMap& destination, size_t spineCount);
  bool ready() const;
  size_t write(uint8_t value) override;
  size_t write(const uint8_t* data, size_t length) override;
  bool finish();

 private:
  enum class Key : uint8_t {
    None,
    Format,
    Version,
    TotalLocations,
    TotalWords,
    TotalCharacters,
    WordsPerPage,
    CharactersPerPage,
    TotalPages,
    Spine,
    Index,
    WordStart,
    WordCount,
    CharacterStart,
    CharacterCount,
    StartLocation,
    EndLocation
  };
  enum class Container : uint8_t { Object, Array };
  static void onKey(void* context, const char* value, size_t length);
  static void onString(void* context, const char* value, size_t length);
  static void onNumber(void* context, const char* value, size_t length);
  static void onBool(void* context, bool value);
  static void onNull(void* context);
  static void onObjectStart(void* context);
  static void onObjectEnd(void* context);
  static void onArrayStart(void* context);
  static void onArrayEnd(void* context);
  void start(Container container);
  void end(Container container);
  void scalar();
  void rejectField();
  void commitRange();

  ReferencePageMap& destination;
  StreamingJsonParser parser;
  std::array<Container, StreamingJsonParser::MAX_NESTING> containers{};
  std::bitset<ReferencePageMap::MAX_SPINE_ENTRIES> seenEntries;
  ReferencePageMap::Range range;
  ReferencePageMap::Units characterRange;
  // The header can follow the spine array, so keep character candidates until finish().
  std::unique_ptr<ReferencePageMap::Units[]> characterRanges;
  size_t bytesRead = 0;
  size_t depth = 0;
  size_t ordinal = 0;
  uint32_t index = 0;
  uint32_t totalWords = 0;
  uint32_t totalCharacters = 0;
  uint32_t wordsPerPage = 0;
  uint32_t charactersPerPage = 0;
  uint32_t totalLocations = 0;
  uint32_t version = 0;
  uint32_t rootKeys = 0;
  uint32_t entryKeys = 0;
  Key key = Key::None;
  bool formatValid = false;
  bool spineOpen = false;
  bool entryOpen = false;
  bool invalidLocation = false;
  bool rootClosed = false;
  bool failed = false;
};
