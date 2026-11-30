"""Run the real SD-font loading path with a controlled font registry."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'src/SdCardFontSystem.cpp').read_text()
start = source.index('void SdCardFontSystem::ensureLoaded(')
end = source.index('void SdCardFontSystem::setupUiFallbacks(', start)
body = source[start:end]
code = r'''
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#define CROSSPOINT_VECTOR_FONTS 1
#define LOG_DBG(...) do {} while (0)
#define LOG_ERR(...) do {} while (0)
struct GfxRenderer {};
struct Settings {
  char sdFontFamilyName[32] = "";
  uint8_t fontPointSize = 23;
  char dictionarySdFontFamilyName[64]{};
  uint8_t dictionaryFontPointSize = 0;
  struct Defaults { char dictionaryFont[64]{}; uint8_t dictionaryFontSize = 0; } defaults;
  bool pinned = false;
  const Defaults* bookDictionaryFontDefaults() const { return pinned ? &defaults : nullptr; }
  int getReaderFontId() const { return 7; }
  bool active = true;
  bool bookReaderSettingsActive() const { return active; }
  void clearSdFontFamily() { sdFontFamilyName[0] = 0; fontPointSize = 14; }
} SETTINGS;
const uint8_t BUILTIN_READER_POINT_SIZES[] = {12, 14, 16, 18};
uint8_t snapToNearestPointSize(const uint8_t*, size_t, uint8_t) { return 14; }
void snapFontPointSizeTo(uint8_t size) { if (size) SETTINGS.fontPointSize = size; }
struct FontFile { uint8_t pointSize = 16; };
struct Family { std::string name; bool vector = false; FontFile file; const FontFile* findNearestSize(uint8_t) const { return &file; } };
struct SdCardFontRegistry { static bool discoveryFailed(int value) { return value != 0; } };
struct Registry {
  bool available = false;
  Family family;
  int discoveryResult = 0;
  int discoverChecked() { return discoveryResult; }
  const Family* findFamily(const char* name) { family.name = name; return available && family.name != "missing" ? &family : nullptr; }
};
struct Manager {
  std::string name;
  uint8_t size = 12;
  bool canLoad = false;
  const std::string& currentFamilyName() const { return name; }
  uint8_t currentPointSize() const { return size; }
  bool loadFamily(const Family& family, GfxRenderer&, uint8_t) {
    if (!canLoad) return false;
    name = family.name; size = family.file.pointSize; return true;
  }
};
struct SdCardFontSystem {
  std::atomic<bool> registryDirty_{false};
  Registry registry_;
  Manager manager_;
  std::string ttfFamily_;
  int ttfFontId_ = 0;
  void ensureLoaded(GfxRenderer&);
  int activateDictionaryFont(GfxRenderer&);
  void restoreBookFont(GfxRenderer&);
  bool loadSelectedFamily(GfxRenderer&, const char*, uint8_t, bool);
  int resolveFontId(const char* name, uint8_t) const { return manager_.name == name ? 12 : ttfFontId_; }
  void unloadCpfonts(GfxRenderer&) { manager_.name.clear(); }
  void unloadTtf(GfxRenderer&) { ttfFamily_.clear(); ttfFontId_ = 0; }
  bool vectorLoads = false;
  uint8_t vectorSize = 0;
  void loadTtfFamily(const Family& f, GfxRenderer&, bool, uint8_t size, bool persist) {
    if (persist) SETTINGS.fontPointSize = 16;
    vectorSize = size;
    ttfFamily_ = vectorLoads ? f.name : "";
    ttfFontId_ = vectorLoads ? 26 : 0;
  }
  void setupUiFallbacks(GfxRenderer&) {}
};
''' + body + r'''
int main() {
  GfxRenderer renderer; SdCardFontSystem fonts;
  std::strcpy(SETTINGS.sdFontFamilyName, "MyFont");
  fonts.ensureLoaded(renderer);
  if (std::strcmp(SETTINGS.sdFontFamilyName, "MyFont") || SETTINGS.fontPointSize != 23) return 1;
  fonts.registry_.available = true; fonts.manager_.name = "MyFont"; fonts.manager_.canLoad = false;
  fonts.ensureLoaded(renderer);
  if (std::strcmp(SETTINGS.sdFontFamilyName, "MyFont") || SETTINGS.fontPointSize != 23) return 2;
  fonts.manager_.canLoad = true;
  fonts.ensureLoaded(renderer);
  if (fonts.manager_.name != "MyFont" || SETTINGS.fontPointSize != 16) return 3;
  SETTINGS.fontPointSize = 23; fonts.registry_.family.vector = true;
  fonts.ensureLoaded(renderer);
  if (std::strcmp(SETTINGS.sdFontFamilyName, "MyFont") || SETTINGS.fontPointSize != 23) return 5;
  fonts.registry_.family.vector = false;
  SETTINGS.active = false; SETTINGS.fontPointSize = 23; fonts.registry_.available = false;
  fonts.ensureLoaded(renderer);
  if (SETTINGS.sdFontFamilyName[0] || SETTINGS.fontPointSize != 14) return 4;
  std::strcpy(SETTINGS.sdFontFamilyName, "Book");
  std::strcpy(SETTINGS.dictionarySdFontFamilyName, "Definitions");
  SETTINGS.fontPointSize = 23; SETTINGS.dictionaryFontPointSize = 15;
  fonts.registry_.available = true;
  if (fonts.activateDictionaryFont(renderer) != 12 || fonts.manager_.name != "Definitions") return 6;
  fonts.restoreBookFont(renderer);
  if (fonts.manager_.name != "Book" || SETTINGS.fontPointSize != 23) return 7;
  std::strcpy(SETTINGS.dictionarySdFontFamilyName, "missing");
  if (fonts.activateDictionaryFont(renderer) != 7 || fonts.manager_.name != "Book") return 8;
  SETTINGS.pinned = true; std::strcpy(SETTINGS.defaults.dictionaryFont, "Global");
  if (fonts.activateDictionaryFont(renderer) != 12 || fonts.manager_.name != "Global") return 13;
  if (std::strcmp(SETTINGS.dictionarySdFontFamilyName, "missing") || SETTINGS.fontPointSize != 23) return 14;
  SETTINGS.pinned = false;
  SETTINGS.dictionarySdFontFamilyName[0] = 0;
  fonts.registry_.family.vector = true; fonts.vectorLoads = true;
  if (fonts.activateDictionaryFont(renderer) != 26 || fonts.vectorSize != 15) return 9;
  fonts.restoreBookFont(renderer);
  if (fonts.vectorSize != 23 || SETTINGS.fontPointSize != 23) return 10;
  std::strcpy(SETTINGS.dictionarySdFontFamilyName, "Definitions");
  fonts.vectorLoads = false;
  if (fonts.activateDictionaryFont(renderer) != 7 || SETTINGS.fontPointSize != 23 ||
      std::strcmp(SETTINGS.sdFontFamilyName,"Book") || SETTINGS.dictionaryFontPointSize != 15 ||
      std::strcmp(SETTINGS.dictionarySdFontFamilyName,"Definitions")) return 11;
  fonts.manager_.name = "Book"; fonts.manager_.size = 15;
  fonts.registry_.discoveryResult = 1; fonts.registryDirty_ = true;
  fonts.restoreBookFont(renderer);
  if (!fonts.manager_.name.empty() || !fonts.registryDirty_ || SETTINGS.fontPointSize != 23) return 12;
  std::puts("Book and dictionary font activation, restoration, and fallback checks passed.");
}
'''
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'test.cpp').write_text(code)
    subprocess.run(['c++', '-std=c++20', str(path / 'test.cpp'), '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True)
