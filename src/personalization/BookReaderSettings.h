#pragma once

#include <ArduinoJson.h>

#include <array>
#include <cstdint>

class CrossPointSettings;

struct ReaderPreferences {
  static constexpr size_t FIELD_COUNT = 15;
  static constexpr uint32_t FONT_BIT = 1U << FIELD_COUNT;
  static constexpr uint32_t DICTIONARY_BIT = FONT_BIT << 1U;
  static constexpr uint32_t INDEXING_BIT = DICTIONARY_BIT << 1U;
  static constexpr uint32_t VERTICAL_MARGIN_BIT = INDEXING_BIT << 1U;
  static constexpr uint32_t INDENT_MODE_BIT = VERTICAL_MARGIN_BIT << 1U;
  static constexpr uint32_t WORD_HOLD_BIT = INDENT_MODE_BIT << 1U;
  static constexpr uint32_t DICTIONARY_FONT_BIT = WORD_HOLD_BIT << 1U;
  static constexpr uint32_t GUIDE_READING_BIT = DICTIONARY_FONT_BIT << 1U;
  static constexpr uint32_t PUBLISHER_PAGES_BIT = GUIDE_READING_BIT << 1U;
  static constexpr uint32_t RULED_LINES_BIT = PUBLISHER_PAGES_BIT << 1U;
  static constexpr uint32_t TEXT_DARKNESS_BIT = RULED_LINES_BIT << 1U;
  static constexpr uint32_t ALL_FIELDS = (TEXT_DARKNESS_BIT << 1U) - 1U;
  std::array<uint8_t, FIELD_COUNT> values{};
  char font[32]{};
  char dictionary[32]{};
  char dictionaryFont[64]{};
  uint8_t dictionaryFontSize = 0;
  uint8_t indexingMethod = 0;
  uint8_t verticalMargin = 5;
  uint8_t wordHoldAction = 0;
  uint8_t guideReading = 0;
  uint8_t publisherPages = 0;
  uint8_t ruledLines = 0;
  uint8_t textDarkness = 0;
  uint8_t paragraphIndentMode = 0;

  static ReaderPreferences capture(const CrossPointSettings& settings);
  void apply(CrossPointSettings& settings, uint32_t mask = ALL_FIELDS) const;
  uint32_t difference(const ReaderPreferences& other) const;
  void write(JsonObject object, uint32_t mask, uint32_t deferredFields = 0) const;
  bool read(JsonObjectConst object, uint32_t& mask);
};

struct BookReaderSettings {
  ReaderPreferences preferences;
  uint32_t mask = 0;
  bool safeMode = false;
  uint8_t autoTurnSeconds = 0;  // Zero means this book has no saved interval.
};

// Owns the temporary projection of book preferences onto the existing reader settings.
class BookReaderSettingsScope {
 public:
  uint8_t savedAutoTurnSeconds() const { return autoTurnSeconds; }
  void setAutoTurnSeconds(uint8_t seconds) { autoTurnSeconds = seconds; }
  bool active() const { return enabled; }
  void begin(CrossPointSettings& settings, const BookReaderSettings& book);
  // Capture can restore Safe Mode's temporary values when a layout control changes.
  BookReaderSettings capture(CrossPointSettings& settings);
  void reset(CrossPointSettings& settings);
  // Null inherits the global choice; an empty string explicitly disables lookup.
  bool setWordHold(CrossPointSettings& settings, uint8_t action);
  bool setDictionaryFont(CrossPointSettings& settings, const char* name, uint8_t size);
  const ReaderPreferences* dictionaryFontDefaults() const {
    return enabled && (overrideMask & ReaderPreferences::DICTIONARY_FONT_BIT) ? &defaults : nullptr;
  }
  bool setDictionary(CrossPointSettings& settings, const char* name);
  void end(CrossPointSettings& settings);
  void beforeGlobalLoad(CrossPointSettings& settings);
  void afterGlobalLoad(CrossPointSettings& settings);
  void writeGlobal(JsonObject object) const;

 private:
  uint8_t autoTurnSeconds = 0;
  bool enabled = false;
  uint32_t overrideMask = 0;
  ReaderPreferences defaults;
  ReaderPreferences lastEffective;
  bool safeMode = false;
  std::array<uint8_t, 3> safeModeUnderlying{};
  void applySafeMode(CrossPointSettings& settings);
  void restoreSafeModeUnderlying(ReaderPreferences& preferences) const;
};
