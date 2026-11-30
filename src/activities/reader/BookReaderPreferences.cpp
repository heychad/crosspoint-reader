#include "BookReaderPreferences.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <PersistableStore.h>
#include <ZipFile.h>
#include <strings.h>

#include "ReadingStatsStore.h"
#include "personalization/AutoTurnInterval.h"
#include "personalization/CrossInkBookSettings.h"

namespace {
constexpr size_t MAX_DOCUMENT_BYTES = 4096;
constexpr const char* FILE_NAME = "/reader_prefs.json";
constexpr const char* LEGACY_FILE_NAME = "/reader_settings.bin";

enum class LegacyLoad { Missing, Loaded, Failed };
struct LegacyContext {
  const std::string& path;
  BookReaderSettings& settings;
  LegacyLoad result = LegacyLoad::Failed;
};
bool readLegacyLocked(void* raw) {
  auto& context = *static_cast<LegacyContext*>(raw);
  const auto status = Storage.lookupPath(context.path.c_str());
  if (status == HalStorage::PathStatus::Failed) return false;
  // Recovery artifacts can contain newer or aliased state. Preserve all of it.
  for (const char* suffix : {".tmp", ".bak"}) {
    if (Storage.lookupPath((context.path + suffix).c_str()) != HalStorage::PathStatus::Missing) return false;
  }
  if (status == HalStorage::PathStatus::Missing) {
    context.result = LegacyLoad::Missing;
    return true;
  }
  HalFile file;
  if (!Storage.openFileForRead("PREFS", context.path, file)) return false;
  auto bytes = makeUniqueNoThrow<uint8_t[]>(256);
  if (!bytes) {
    LOG_ERR("PREFS", "Could not allocate 256 bytes for CrossInk settings");
    file.close();
    return false;
  }
  const size_t size = file.fileSize();
  const bool read = size > 0 && size <= 256 && file.read(bytes.get(), size) == static_cast<int>(size);
  const bool closed = file.close();
  crossink::BookSettingsPreview preview;
  if (!read || !closed || !crossink::decodeBookSettings(bytes.get(), size, preview)) return false;
  context.settings.autoTurnSeconds = preview.autoTurnSeconds;
  context.settings.safeMode = (preview.extraFlags & 0x10) != 0;
  static_assert(ReaderPreferences::FIELD_COUNT == 15);
  // A point size without its font could select a different built-in size.
  static_assert(ReaderPreferences::FONT_BIT == (1U << 15));
  static_assert(ReaderPreferences::INDEXING_BIT == (1U << 17));
  context.settings.mask = preview.nativeMask;
  if (!(preview.nativeMask & ReaderPreferences::FONT_BIT)) context.settings.mask &= ~1U;
  static_assert(sizeof(preview.font) == sizeof(context.settings.preferences.font));
  memcpy(context.settings.preferences.font, preview.font, sizeof(preview.font));
  static_assert(ReaderPreferences::DICTIONARY_FONT_BIT == (1U << 21));
  static_assert(sizeof(preview.dictionaryFont) == sizeof(context.settings.preferences.dictionaryFont));
  memcpy(context.settings.preferences.dictionaryFont, preview.dictionaryFont, sizeof(preview.dictionaryFont));
  context.settings.preferences.dictionaryFontSize = preview.dictionaryFontSize;
  static_assert(ReaderPreferences::GUIDE_READING_BIT == (1U << 22));
  static_assert(ReaderPreferences::PUBLISHER_PAGES_BIT == (1U << 23));
  static_assert(ReaderPreferences::RULED_LINES_BIT == (1U << 24));
  context.settings.preferences.ruledLines = preview.ruledLines;
  static_assert(ReaderPreferences::TEXT_DARKNESS_BIT == (1U << 25));
  context.settings.preferences.textDarkness = preview.textDarkness;
  context.settings.preferences.publisherPages = preview.publisherPages;
  context.settings.preferences.guideReading = preview.guideReading;
  context.settings.preferences.indexingMethod = preview.indexingMethod;
  static_assert(ReaderPreferences::VERTICAL_MARGIN_BIT == (1U << 18));
  context.settings.preferences.verticalMargin = preview.verticalMargin;
  static_assert(ReaderPreferences::INDENT_MODE_BIT == (1U << 19));
  static_assert(ReaderPreferences::WORD_HOLD_BIT == (1U << 20));
  context.settings.preferences.wordHoldAction = preview.wordHoldAction;
  context.settings.preferences.paragraphIndentMode = preview.paragraphIndentMode;
  for (size_t i = 0; i < ReaderPreferences::FIELD_COUNT; ++i)
    context.settings.preferences.values[i] = preview.values[i];
  context.result = LegacyLoad::Loaded;
  return true;
}
LegacyLoad readLegacy(const std::string& path, BookReaderSettings& settings) {
  LegacyContext context{path, settings};
  if (!Storage.withStorageLock(readLegacyLocked, &context)) return LegacyLoad::Failed;
  return context.result;
}

LegacyLoad readLegacyBook(const std::string& cachePath, const std::string& bookPath, BookReaderSettings& settings) {
  auto result = readLegacy(cachePath + LEGACY_FILE_NAME, settings);
  if (result != LegacyLoad::Missing) return result;
  const std::string oldCache =
      "/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(bookPath.data(), bookPath.size()));
  return oldCache == cachePath ? result : readLegacy(oldCache + LEGACY_FILE_NAME, settings);
}

bool existingDocument(const std::string& path, std::string& found) {
  for (const char* suffix : {"", ".bak", ".tmp"}) {
    const auto candidate = path + suffix;
    const auto status = Storage.lookupPath(candidate.c_str());
    if (status == HalStorage::PathStatus::Failed) return false;
    if (status == HalStorage::PathStatus::Present) {
      found = candidate;
      return true;
    }
  }
  found.clear();
  return true;
}

bool readLegacyDictionary(const std::string& cachePath, const std::string& bookPath, BookReaderSettings& settings,
                          bool& found) {
  found = false;
  const std::string oldCache =
      "/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(bookPath.data(), bookPath.size()));
  for (const auto& cache : {cachePath, oldCache}) {
    const auto path = cache + "/dictionary.bin";
    const auto status = Storage.lookupPath(path.c_str());
    if (status == HalStorage::PathStatus::Failed) return false;
    if (status == HalStorage::PathStatus::Missing) continue;
    HalFile file;
    if (!Storage.openFileForRead("PREFS", path, file)) return false;
    const auto size = file.fileSize();
    char value[128]{};
    if (size >= sizeof(value)) return false;
    const bool read = file.read(value, size) == static_cast<int>(size);
    if (!file.close() || !read || strlen(value) != size) return false;
    found = true;
    if (!size) return true;  // CrossInk's empty file means inherit global.
    std::string name = value;
    const char* prefixes[] = {"/dictionaries/", "/.dictionaries/"};
    bool recognized = false;
    for (const auto* prefix : prefixes) {
      const size_t length = strlen(prefix);
      if (strncasecmp(name.c_str(), prefix, length) == 0) {
        name.erase(0, length);
        recognized = true;
        break;
      }
    }
    if (!name.empty() && name.back() == '/') name.pop_back();
    // CrossInk stores root/folder/index-stem; native settings store the folder.
    const auto separator = name.find('/');
    if (separator != std::string::npos) {
      const auto stem = name.substr(separator + 1);
      if (stem.empty() || stem.front() == '.' || stem.find_first_of("/\\") != std::string::npos) return false;
      name.resize(separator);
    }
    if (!recognized || name.empty() || name.size() >= sizeof(settings.preferences.dictionary) || name.front() == '.' ||
        name.find_first_of("/\\") != std::string::npos)
      return false;
    // The native resolver prefers the visible root. Do not translate a choice
    // when a same-named folder in the other root could select different data.
    const char* otherRoot = strncasecmp(value, "/.dictionaries/", 15) == 0 ? "/dictionaries/" : "/.dictionaries/";
    if (Storage.lookupPath((std::string(otherRoot) + name).c_str()) != HalStorage::PathStatus::Missing) return false;
    strcpy(settings.preferences.dictionary, name.c_str());
    settings.mask |= ReaderPreferences::DICTIONARY_BIT;
    return true;
  }
  return true;
}

bool readPreferences(const std::string& path, JsonDocument& document, BookReaderSettings& settings) {
  if (!PersistableStoreBase::readDocFromFile(path.c_str(), document, MAX_DOCUMENT_BYTES) ||
      !document["version"].is<unsigned>() || document["version"].as<unsigned>() != 1 ||
      !document["overrides"].is<JsonObjectConst>())
    return false;
  const auto interval = document["autoTurnSeconds"];
  if (!interval.isUnbound() &&
      (!interval.is<uint8_t>() || autoturn::fromCrossInk(interval.as<uint8_t>()) != interval.as<uint8_t>()))
    return false;
  settings.autoTurnSeconds = interval | 0;
  const auto safeMode = document["safeMode"];
  if (!safeMode.isUnbound() && !safeMode.is<bool>()) return false;
  settings.safeMode = safeMode | false;
  return settings.preferences.read(document["overrides"].as<JsonObjectConst>(), settings.mask);
}
}  // namespace

bool BookReaderPreferences::load(const std::string& cachePath, const std::string& bookPath,
                                 BookReaderSettings& settings) {
  settings = {};
  deferredFields = 0;
  deferIntervalImport = false;
  legacyLoaded = false;
  legacySettings = {};
  destination = readingstats::bookDirectory(cachePath) + FILE_NAME;
  source.clear();
  writable = existingDocument(destination, source);
  if (writable && source.empty()) writable = existingDocument(cachePath + FILE_NAME, source);
  if (source.empty()) {
    const std::string legacy =
        "/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(bookPath.data(), bookPath.size()));
    if (writable) writable = existingDocument(readingstats::bookDirectory(legacy) + FILE_NAME, source);
    if (writable && source.empty()) writable = existingDocument(legacy + FILE_NAME, source);
  }
  if (!writable) return false;
  if (source.empty()) {
    const auto legacy = readLegacyBook(cachePath, bookPath, settings);
    writable = legacy != LegacyLoad::Failed;
    legacyLoaded = legacy == LegacyLoad::Loaded;
    bool dictionaryFound = false;
    if (writable) writable = readLegacyDictionary(cachePath, bookPath, settings, dictionaryFound);
    legacyLoaded |= dictionaryFound;
    if (legacyLoaded) legacySettings = settings;
    if (!writable) settings = {};
    return writable;
  }
  JsonDocument document;
  writable = readPreferences(source, document, settings);
  if (writable && document["overrides"]["dictionaryName"].isUnbound()) {
    bool dictionaryFound = false;
    writable = readLegacyDictionary(cachePath, bookPath, settings, dictionaryFound);
    legacyLoaded = dictionaryFound;
    if (legacyLoaded) legacySettings = settings;
  }
  const bool missingFont = document["overrides"]["dictionaryFont"].isUnbound();
  const bool missingInterval = document["autoTurnSeconds"].isUnbound();
  const bool missingPublisherPages = document["overrides"]["publisherPageNumbers"].isUnbound();
  const bool missingRuling = document["overrides"]["ruledLines"].isUnbound();
  const bool missingDarkness = document["overrides"]["textDarkness"].isUnbound();
  if (writable && (missingFont || missingInterval || missingPublisherPages || missingRuling || missingDarkness)) {
    BookReaderSettings old;
    const auto legacy = readLegacyBook(cachePath, bookPath, old);
    if (legacy == LegacyLoad::Failed) {
      // Retry this optional import on reopen. Other native preferences can still be saved.
      if (missingFont) deferredFields |= ReaderPreferences::DICTIONARY_FONT_BIT;
      deferIntervalImport = missingInterval;
      if (missingPublisherPages) deferredFields |= ReaderPreferences::PUBLISHER_PAGES_BIT;
      if (missingDarkness) deferredFields |= ReaderPreferences::TEXT_DARKNESS_BIT;
      if (missingRuling) deferredFields |= ReaderPreferences::RULED_LINES_BIT;
    } else if (missingFont && (old.mask & ReaderPreferences::DICTIONARY_FONT_BIT)) {
      memcpy(settings.preferences.dictionaryFont, old.preferences.dictionaryFont,
             sizeof(old.preferences.dictionaryFont));
      settings.preferences.dictionaryFontSize = old.preferences.dictionaryFontSize;
      settings.mask |= ReaderPreferences::DICTIONARY_FONT_BIT;
    }
    if (missingPublisherPages && legacy == LegacyLoad::Loaded && (old.mask & ReaderPreferences::PUBLISHER_PAGES_BIT)) {
      settings.preferences.publisherPages = old.preferences.publisherPages;
      settings.mask |= ReaderPreferences::PUBLISHER_PAGES_BIT;
    }
    if (missingRuling && legacy == LegacyLoad::Loaded && (old.mask & ReaderPreferences::RULED_LINES_BIT)) {
      settings.preferences.ruledLines = old.preferences.ruledLines;
      settings.mask |= ReaderPreferences::RULED_LINES_BIT;
    }
    if (missingDarkness && legacy == LegacyLoad::Loaded && (old.mask & ReaderPreferences::TEXT_DARKNESS_BIT)) {
      settings.preferences.textDarkness = old.preferences.textDarkness;
      settings.mask |= ReaderPreferences::TEXT_DARKNESS_BIT;
    }
    if (missingInterval && legacy == LegacyLoad::Loaded) settings.autoTurnSeconds = old.autoTurnSeconds;
  }
  if (!writable) {
    settings = {};
    LOG_ERR("PREFS", "Keeping unreadable or unsupported book preferences at %s", source.c_str());
  }
  return writable;
}

bool BookReaderPreferences::save(const BookReaderSettings& settings, bool resetAll) {
  if (!writable || destination.empty()) return false;
  JsonDocument document;
  std::string current;
  if (!existingDocument(destination, current)) return false;
  if (!current.empty()) source = current;
  if (legacyLoaded && source.empty() && settings.safeMode == legacySettings.safeMode &&
      settings.autoTurnSeconds == legacySettings.autoTurnSeconds && settings.mask == legacySettings.mask &&
      (settings.preferences.difference(legacySettings.preferences) & settings.mask) == 0)
    return true;
  if (!source.empty()) {
    BookReaderSettings previous;
    if (!readPreferences(source, document, previous)) {
      writable = false;
      LOG_ERR("PREFS", "Keeping changed or unreadable book preferences at %s", source.c_str());
      return false;
    }
  } else if (settings.mask == 0 && !settings.safeMode && !settings.autoTurnSeconds && !legacyLoaded) {
    return true;
  }
  // A recovered temp may be the only valid copy. Preserve it before reusing staging.
  if (source == destination + ".tmp") {
    if (!Storage.rename(source.c_str(), destination.c_str())) return false;
    source = destination;
  }
  document["version"] = 1;
  document["safeMode"] = settings.safeMode;
  const bool writeInterval = resetAll || !deferIntervalImport || settings.autoTurnSeconds != 0;
  if (writeInterval) document["autoTurnSeconds"] = settings.autoTurnSeconds;
  auto overrides = document["overrides"].is<JsonObject>() ? document["overrides"].as<JsonObject>()
                                                          : document["overrides"].to<JsonObject>();
  const uint32_t pending = resetAll ? 0 : (deferredFields & ~settings.mask);
  settings.preferences.write(overrides, settings.mask, pending);
  const auto directory = destination.substr(0, destination.find_last_of('/'));
  if (!Storage.mkdir(directory.c_str()) && !Storage.exists(directory.c_str())) return false;
  if (!PersistableStoreBase::writeDocToFileAtomic(destination.c_str(), document, MAX_DOCUMENT_BYTES)) {
    LOG_ERR("PREFS", "Could not save book preferences at %s", destination.c_str());
    return false;
  }
  source = destination;
  deferredFields = pending;
  if (writeInterval) deferIntervalImport = false;
  legacyLoaded = false;
  return true;
}

bool BookReaderPreferences::prepareMove(const std::string& cachePath, const std::string& bookPath) {
  BookReaderPreferences store;
  BookReaderSettings settings;
  if (!store.load(cachePath, bookPath, settings)) return false;
  // A move would strand unsupported CrossInk settings at the original path.
  if (store.legacyLoaded) return false;
  const auto legacyCache = "/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(bookPath.data(), bookPath.size()));
  for (const auto& candidate : {cachePath + LEGACY_FILE_NAME, legacyCache + LEGACY_FILE_NAME}) {
    for (const char* suffix : {"", ".tmp", ".bak"}) {
      if (Storage.lookupPath((candidate + suffix).c_str()) != HalStorage::PathStatus::Missing) return false;
    }
  }
  if (store.source.empty()) return true;
  if (!store.save(settings)) return false;
  JsonDocument document;
  if (!readPreferences(store.destination, document, settings)) return false;
  // Keep a second copy with the original book if the surrounding move cannot roll back.
  return PersistableStoreBase::writeDocToFileAtomic((cachePath + FILE_NAME).c_str(), document, MAX_DOCUMENT_BYTES);
}
