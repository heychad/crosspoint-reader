#include "BookReaderSettings.h"

#include <CrossPointSettings.h>

#include <cstring>

#include "CrossInkFontName.h"
#include "ReaderWordHold.h"

namespace {
bool validDictionary(const char* name) {
  return name && strlen(name) < sizeof(ReaderPreferences::dictionary) && name[0] != '.' &&
         strpbrk(name, "/\\") == nullptr;
}
struct Field {
  const char* key;
  uint8_t CrossPointSettings::* member;
  uint8_t minimum;
  uint8_t maximum;
};
constexpr std::array<Field, ReaderPreferences::FIELD_COUNT> FIELDS = {{
    {"fontSize", &CrossPointSettings::fontPointSize, 8, 255},
    {"lineHeightPercent", &CrossPointSettings::lineHeightPercent, readerlinespacing::MIN_PERCENT,
     readerlinespacing::MAX_PERCENT},
    {"wordSpacing", &CrossPointSettings::wordSpacing, 50, 200},
    {"characterSpacing", &CrossPointSettings::characterSpacing, 0, 4},
    {"orientation", &CrossPointSettings::orientation, 0, 3},
    {"screenMarginHorizontal", &CrossPointSettings::screenMargin, 5, 150},
    {"paragraphAlignment", &CrossPointSettings::paragraphAlignment, 0, 4},
    {"extraParagraphSpacing", &CrossPointSettings::extraParagraphSpacing, 0, 1},
    {"paragraphIndentSpaces", &CrossPointSettings::paragraphIndentSpaces, 0, 5},
    {"hyphenationEnabled", &CrossPointSettings::hyphenationEnabled, 0, 1},
    {"embeddedStyle", &CrossPointSettings::embeddedStyle, 0, 1},
    {"textAntiAliasing", &CrossPointSettings::textAntiAliasing, 0, 1},
    {"imageRendering", &CrossPointSettings::imageRendering, 0, 3},
    {"focusReadingEnabled", &CrossPointSettings::focusReadingEnabled, 0, 1},
    {"epubRenderMode", &CrossPointSettings::epubRenderMode, 0, EPUB_RENDER_MODE_COUNT - 1},
}};
constexpr size_t LINE_HEIGHT = 1;
constexpr size_t EMBEDDED_STYLE = 10;
constexpr size_t FOCUS_READING = 13;
constexpr size_t RENDER_MODE = 14;
constexpr uint32_t SAFE_MODE_FIELDS =
    (1U << EMBEDDED_STYLE) | (1U << FOCUS_READING) | ReaderPreferences::GUIDE_READING_BIT;
constexpr uint32_t SAFE_MODE_EXIT_FIELDS = SAFE_MODE_FIELDS | (1U << RENDER_MODE);
}  // namespace

ReaderPreferences ReaderPreferences::capture(const CrossPointSettings& settings) {
  ReaderPreferences result;
  for (size_t i = 0; i < FIELDS.size(); ++i) result.values[i] = settings.*FIELDS[i].member;
  static_assert(sizeof(result.font) == sizeof(settings.sdFontFamilyName));
  memcpy(result.font, settings.sdFontFamilyName, sizeof(result.font));
  result.font[sizeof(result.font) - 1] = '\0';
  static_assert(sizeof(result.dictionary) == sizeof(settings.dictionaryName));
  memcpy(result.dictionary, settings.dictionaryName, sizeof(result.dictionary));
  result.dictionary[sizeof(result.dictionary) - 1] = '\0';
  static_assert(sizeof(result.dictionaryFont) == sizeof(settings.dictionarySdFontFamilyName));
  memcpy(result.dictionaryFont, settings.dictionarySdFontFamilyName, sizeof(result.dictionaryFont));
  result.dictionaryFont[sizeof(result.dictionaryFont) - 1] = 0;
  result.dictionaryFontSize = settings.dictionaryFontPointSize;
  result.indexingMethod = settings.indexingMethod;
  result.ruledLines = settings.ruledLines;
  result.textDarkness = settings.textDarkness;
  result.publisherPages = settings.publisherPageNumbers;
  result.guideReading = settings.guideReadingEnabled;
  result.verticalMargin = settings.screenMarginVertical;
  result.wordHoldAction = settings.wordHoldAction;
  result.paragraphIndentMode = settings.paragraphIndentMode;
  return result;
}

void ReaderPreferences::apply(CrossPointSettings& settings, uint32_t mask) const {
  for (size_t i = 0; i < FIELDS.size(); ++i)
    if (mask & (1U << i)) settings.*FIELDS[i].member = values[i];
  if (mask & FONT_BIT) memcpy(settings.sdFontFamilyName, font, sizeof(font));
  if (mask & DICTIONARY_BIT) memcpy(settings.dictionaryName, dictionary, sizeof(dictionary));
  if (mask & DICTIONARY_FONT_BIT) {
    memcpy(settings.dictionarySdFontFamilyName, dictionaryFont, sizeof(dictionaryFont));
    settings.dictionaryFontPointSize = dictionaryFontSize;
  }
  if (mask & INDEXING_BIT) settings.indexingMethod = indexingMethod;
  if (mask & RULED_LINES_BIT) settings.ruledLines = ruledLines;
  if (mask & TEXT_DARKNESS_BIT) settings.textDarkness = textDarkness;
  if (mask & PUBLISHER_PAGES_BIT) settings.publisherPageNumbers = publisherPages;
  if (mask & GUIDE_READING_BIT) settings.guideReadingEnabled = guideReading;
  if (mask & VERTICAL_MARGIN_BIT) settings.screenMarginVertical = verticalMargin;
  if (mask & WORD_HOLD_BIT) settings.wordHoldAction = wordHoldAction;
  if (mask & INDENT_MODE_BIT) settings.paragraphIndentMode = paragraphIndentMode;
}

uint32_t ReaderPreferences::difference(const ReaderPreferences& other) const {
  uint32_t mask = 0;
  for (size_t i = 0; i < FIELDS.size(); ++i)
    if (values[i] != other.values[i]) mask |= 1U << i;
  if (strcmp(font, other.font) != 0) mask |= FONT_BIT;
  if (strcmp(dictionary, other.dictionary) != 0) mask |= DICTIONARY_BIT;
  if (strcmp(dictionaryFont, other.dictionaryFont) || dictionaryFontSize != other.dictionaryFontSize)
    mask |= DICTIONARY_FONT_BIT;
  if (indexingMethod != other.indexingMethod) mask |= INDEXING_BIT;
  if (verticalMargin != other.verticalMargin) mask |= VERTICAL_MARGIN_BIT;
  if (ruledLines != other.ruledLines) mask |= RULED_LINES_BIT;
  if (textDarkness != other.textDarkness) mask |= TEXT_DARKNESS_BIT;
  if (publisherPages != other.publisherPages) mask |= PUBLISHER_PAGES_BIT;
  if (guideReading != other.guideReading) mask |= GUIDE_READING_BIT;
  if (wordHoldAction != other.wordHoldAction) mask |= WORD_HOLD_BIT;
  if (paragraphIndentMode != other.paragraphIndentMode) mask |= INDENT_MODE_BIT;
  return mask;
}

void ReaderPreferences::write(JsonObject object, uint32_t mask, uint32_t deferredFields) const {
  object.remove("screenMargin");
  for (size_t i = 0; i < FIELDS.size(); ++i) {
    object.remove(FIELDS[i].key);
    if (mask & (1U << i)) object[FIELDS[i].key] = values[i];
  }
  object.remove("lineHeight");
  if (mask & (1U << LINE_HEIGHT)) object["lineHeight"] = readerlinespacing::nearestPreset(values[LINE_HEIGHT]);
  // A null marker means this book inherits the default, even with a legacy file present.
  if (!(deferredFields & PUBLISHER_PAGES_BIT)) {
    if (mask & PUBLISHER_PAGES_BIT)
      object["publisherPageNumbers"] = publisherPages;
    else
      object["publisherPageNumbers"] = nullptr;
  }
  if (!(deferredFields & RULED_LINES_BIT)) {
    if (mask & RULED_LINES_BIT)
      object["ruledLines"] = ruledLines;
    else
      object["ruledLines"] = nullptr;
  }
  if (!(deferredFields & TEXT_DARKNESS_BIT)) {
    if (mask & TEXT_DARKNESS_BIT)
      object["textDarkness"] = textDarkness;
    else
      object["textDarkness"] = nullptr;
  }
  object.remove("guideReadingEnabled");
  if (mask & GUIDE_READING_BIT) object["guideReadingEnabled"] = guideReading;
  object.remove("indexingMethod");
  object.remove("screenMarginVertical");
  object.remove("wordHoldAction");
  if (mask & WORD_HOLD_BIT) object["wordHoldAction"] = wordHoldAction;
  object.remove("paragraphIndentMode");
  if (mask & INDENT_MODE_BIT) object["paragraphIndentMode"] = paragraphIndentMode;
  if (mask & VERTICAL_MARGIN_BIT) object["screenMarginVertical"] = verticalMargin;
  if (mask & INDEXING_BIT) object["indexingMethod"] = indexingMethod;
  object.remove("sdFontFamilyName");
  if (mask & FONT_BIT) object["sdFontFamilyName"] = font;
  const bool writeDictionaryFont = !(deferredFields & DICTIONARY_FONT_BIT);
  if (writeDictionaryFont && (mask & DICTIONARY_FONT_BIT)) {
    object["dictionaryFont"] = dictionaryFont;
    object["dictionaryFontSize"] = dictionaryFontSize;
  } else if (writeDictionaryFont) {
    object["dictionaryFont"] = nullptr;  // A reset suppresses legacy re-import.
    object.remove("dictionaryFontSize");
  }
  if (mask & DICTIONARY_BIT)
    object["dictionaryName"] = dictionary;
  else
    object["dictionaryName"] = nullptr;
}

bool ReaderPreferences::read(JsonObjectConst object, uint32_t& mask) {
  mask = 0;
  const auto legacyMargin = object["screenMargin"];
  if (!legacyMargin.isNull()) {
    if (!legacyMargin.is<uint8_t>() || legacyMargin.as<uint8_t>() < 5 || legacyMargin.as<uint8_t>() > 40) return false;
    if (object["screenMarginHorizontal"].isNull()) {
      values[5] = legacyMargin.as<uint8_t>();
      mask |= 1U << 5;
    }
    if (object["screenMarginVertical"].isNull()) {
      verticalMargin = legacyMargin.as<uint8_t>();
      mask |= VERTICAL_MARGIN_BIT;
    }
  }
  for (size_t i = 0; i < FIELDS.size(); ++i) {
    const auto value = object[FIELDS[i].key];
    if (value.isNull()) continue;
    if (!value.is<uint8_t>()) return false;
    const auto numeric = value.as<uint8_t>();
    if (numeric < FIELDS[i].minimum || numeric > FIELDS[i].maximum) return false;
    values[i] = numeric;
    mask |= 1U << i;
  }
  const auto legacyHeight = object["lineHeight"];
  if ((mask & (1U << LINE_HEIGHT)) || !legacyHeight.isNull()) {
    // Older builds leave the unknown percentage in place while rewriting or
    // removing the preset. Its absence means the override was reset.
    if (legacyHeight.isNull()) {
      mask &= ~(1U << LINE_HEIGHT);
    } else {
      if (!legacyHeight.is<uint8_t>() || legacyHeight.as<uint8_t>() >= sizeof(readerlinespacing::PRESET_PERCENTAGES))
        return false;
      const uint8_t preset = legacyHeight.as<uint8_t>();
      if (!(mask & (1U << LINE_HEIGHT)) || readerlinespacing::nearestPreset(values[LINE_HEIGHT]) != preset)
        values[LINE_HEIGHT] = readerlinespacing::fromPreset(preset);
      mask |= 1U << LINE_HEIGHT;
    }
  }
  const auto name = object["sdFontFamilyName"];
  if (!name.isNull()) {
    if (!name.is<const char*>() || strlen(name.as<const char*>()) >= sizeof(font)) return false;
    strcpy(font, name.as<const char*>());
    mask |= FONT_BIT;
  }
  const auto ruling = object["ruledLines"];
  if (!ruling.isNull()) {
    if (!ruling.is<uint8_t>() || ruling.as<uint8_t>() > 3) return false;
    ruledLines = ruling.as<uint8_t>();
    mask |= RULED_LINES_BIT;
  }
  const auto darkness = object["textDarkness"];
  if (!darkness.isNull()) {
    if (!darkness.is<uint8_t>() || darkness.as<uint8_t>() > 2) return false;
    textDarkness = darkness.as<uint8_t>();
    mask |= TEXT_DARKNESS_BIT;
  }
  const auto publisher = object["publisherPageNumbers"];
  if (!publisher.isNull()) {
    if (!publisher.is<uint8_t>() || publisher.as<uint8_t>() > 1) return false;
    publisherPages = publisher.as<uint8_t>();
    mask |= PUBLISHER_PAGES_BIT;
  }
  const auto guide = object["guideReadingEnabled"];
  if (!guide.isNull()) {
    if (!guide.is<uint8_t>() || guide.as<uint8_t>() > 1) return false;
    guideReading = guide.as<uint8_t>();
    mask |= GUIDE_READING_BIT;
  }
  const auto indexing = object["indexingMethod"];
  const auto hold = object["wordHoldAction"];
  if (!hold.isNull()) {
    if (!hold.is<uint8_t>() || hold.as<uint8_t>() > wordhold::Ask) return false;
    wordHoldAction = hold.as<uint8_t>();
    mask |= WORD_HOLD_BIT;
  }
  const auto indentMode = object["paragraphIndentMode"];
  if (!indentMode.isNull()) {
    if (!indentMode.is<uint8_t>() || indentMode.as<uint8_t>() > 2) return false;
    paragraphIndentMode = indentMode.as<uint8_t>();
    mask |= INDENT_MODE_BIT;
  }
  const auto margin = object["screenMarginVertical"];
  if (!margin.isNull()) {
    if (!margin.is<uint8_t>() || margin.as<uint8_t>() < 5 || margin.as<uint8_t>() > 150) return false;
    verticalMargin = margin.as<uint8_t>();
    mask |= VERTICAL_MARGIN_BIT;
  }
  if (!indexing.isNull()) {
    if (!indexing.is<uint8_t>() || indexing.as<uint8_t>() >= CrossPointSettings::INDEXING_METHOD_COUNT) return false;
    indexingMethod = indexing.as<uint8_t>();
    mask |= INDEXING_BIT;
  }
  const auto chosenFont = object["dictionaryFont"];
  const auto chosenSize = object["dictionaryFontSize"];
  if (!chosenFont.isNull()) {
    if (!chosenFont.is<const char*>() || !chosenSize.is<uint8_t>()) return false;
    const auto text = chosenFont.as<JsonString>();
    if (text.size() != strlen(text.c_str()) ||
        (text.size() && !crossink::compatibleFontName(text.c_str(), text.size(), sizeof(dictionaryFont))))
      return false;
    strcpy(dictionaryFont, text.c_str());
    dictionaryFontSize = chosenSize.as<uint8_t>();
    mask |= DICTIONARY_FONT_BIT;
  } else if (!chosenSize.isNull())
    return false;
  const auto selectedDictionary = object["dictionaryName"];
  if (!selectedDictionary.isNull()) {
    if (!selectedDictionary.is<const char*>()) return false;
    const auto text = selectedDictionary.as<JsonString>();
    if (text.size() != strlen(text.c_str()) || !validDictionary(text.c_str())) return false;
    strcpy(dictionary, text.c_str());
    mask |= DICTIONARY_BIT;
  }
  return true;
}

bool BookReaderSettingsScope::setWordHold(CrossPointSettings& settings, uint8_t action) {
  if (!enabled || action > wordhold::UseGlobal) return false;
  capture(settings);
  if (action == wordhold::UseGlobal) {
    defaults.apply(settings, ReaderPreferences::WORD_HOLD_BIT);
    overrideMask &= ~ReaderPreferences::WORD_HOLD_BIT;
  } else {
    settings.wordHoldAction = action;
    overrideMask |= ReaderPreferences::WORD_HOLD_BIT;
  }
  lastEffective = ReaderPreferences::capture(settings);
  return true;
}

bool BookReaderSettingsScope::setDictionaryFont(CrossPointSettings& settings, const char* name, uint8_t size) {
  if (!enabled ||
      (name && !crossink::compatibleFontName(name, strlen(name), sizeof(settings.dictionarySdFontFamilyName))))
    return false;
  capture(settings);
  if (name) {
    if (name != settings.dictionarySdFontFamilyName) strcpy(settings.dictionarySdFontFamilyName, name);
    settings.dictionaryFontPointSize = size;
    overrideMask |= ReaderPreferences::DICTIONARY_FONT_BIT;
  } else {
    defaults.apply(settings, ReaderPreferences::DICTIONARY_FONT_BIT);
    overrideMask &= ~ReaderPreferences::DICTIONARY_FONT_BIT;
  }
  lastEffective = ReaderPreferences::capture(settings);
  return true;
}

bool BookReaderSettingsScope::setDictionary(CrossPointSettings& settings, const char* name) {
  if (!enabled || (name && !validDictionary(name))) return false;
  capture(settings);
  if (name) {
    strcpy(settings.dictionaryName, name);
    overrideMask |= ReaderPreferences::DICTIONARY_BIT;
  } else {
    defaults.apply(settings, ReaderPreferences::DICTIONARY_BIT);
    overrideMask &= ~ReaderPreferences::DICTIONARY_BIT;
  }
  lastEffective = ReaderPreferences::capture(settings);
  return true;
}

void BookReaderSettingsScope::begin(CrossPointSettings& settings, const BookReaderSettings& book) {
  if (enabled) end(settings);
  defaults = ReaderPreferences::capture(settings);
  overrideMask = book.mask & ReaderPreferences::ALL_FIELDS;
  book.preferences.apply(settings, overrideMask);
  autoTurnSeconds = book.autoTurnSeconds;
  safeMode = book.safeMode;
  if (safeMode) applySafeMode(settings);
  lastEffective = ReaderPreferences::capture(settings);
  enabled = true;
}

void BookReaderSettingsScope::applySafeMode(CrossPointSettings& settings) {
  safeModeUnderlying = {settings.embeddedStyle, settings.focusReadingEnabled, settings.guideReadingEnabled};
  settings.embeddedStyle = 0;
  settings.focusReadingEnabled = 0;
  settings.guideReadingEnabled = 0;
}

void BookReaderSettingsScope::restoreSafeModeUnderlying(ReaderPreferences& preferences) const {
  preferences.values[EMBEDDED_STYLE] = safeModeUnderlying[0];
  preferences.values[FOCUS_READING] = safeModeUnderlying[1];
  preferences.guideReading = safeModeUnderlying[2];
}

BookReaderSettings BookReaderSettingsScope::capture(CrossPointSettings& settings) {
  auto current = ReaderPreferences::capture(settings);
  const uint32_t changed = current.difference(lastEffective);
  lastEffective = current;
  if (safeMode) {
    if (changed & SAFE_MODE_EXIT_FIELDS) {
      // An edited Safe Mode control wins; restore only its unedited companions.
      if (!(changed & (1U << EMBEDDED_STYLE))) current.values[EMBEDDED_STYLE] = safeModeUnderlying[0];
      if (!(changed & (1U << FOCUS_READING))) current.values[FOCUS_READING] = safeModeUnderlying[1];
      if (!(changed & ReaderPreferences::GUIDE_READING_BIT)) current.guideReading = safeModeUnderlying[2];
      current.apply(settings, SAFE_MODE_FIELDS & ~changed);
      safeMode = false;
      lastEffective = current;
    } else {
      restoreSafeModeUnderlying(current);
    }
  }
  // Unedited overrides stay pinned even when a new global default happens to match them.
  overrideMask = (overrideMask & ~changed) | (current.difference(defaults) & changed);
  return {current, overrideMask, safeMode, autoTurnSeconds};
}

void BookReaderSettingsScope::reset(CrossPointSettings& settings) {
  if (!enabled) return;
  overrideMask = 0;
  autoTurnSeconds = 0;
  safeMode = false;
  defaults.apply(settings);
  lastEffective = defaults;
}

void BookReaderSettingsScope::end(CrossPointSettings& settings) {
  if (!enabled) return;
  defaults.apply(settings);
  enabled = false;
  overrideMask = 0;
  safeMode = false;
}

void BookReaderSettingsScope::beforeGlobalLoad(CrossPointSettings& settings) {
  if (!enabled) return;
  capture(settings);
  defaults.apply(settings);
}

void BookReaderSettingsScope::afterGlobalLoad(CrossPointSettings& settings) {
  if (!enabled) return;
  defaults = ReaderPreferences::capture(settings);
  if (safeMode) restoreSafeModeUnderlying(lastEffective);
  lastEffective.apply(settings, overrideMask);
  if (safeMode) applySafeMode(settings);
  lastEffective = ReaderPreferences::capture(settings);
}

void BookReaderSettingsScope::writeGlobal(JsonObject object) const {
  if (enabled) defaults.write(object, ReaderPreferences::ALL_FIELDS);
}
