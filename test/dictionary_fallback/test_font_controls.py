"""Check the on-device and web dictionary setting values against a changing font inventory."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/SettingsList.h").read_text()
methods = source[source.index("inline SettingInfo buildDictionaryFontFamilySetting"):
                 source.index("// Build the dictionary selection setting")]
fixture = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
enum class StrId { STR_DICTIONARY_FONT, STR_DICTIONARY_FONT_SIZE, STR_CAT_READER };
enum class SettingType { ENUM };
#define tr(key) #key
struct SettingInfo {
  StrId nameId, category;
  SettingType type;
  const char* key;
  std::vector<std::string> enumStringValues;
  std::function<uint8_t()> valueGetter;
  std::function<void(uint8_t)> valueSetter;
};
struct Family { std::string name; };
struct SdCardFontRegistry {
  std::vector<Family> families;
  const auto& getFamilies() const { return families; }
  bool findFamily(const char* name) const {
    return std::any_of(families.begin(), families.end(), [name](const Family& f){return f.name == name;});
  }
};
const std::vector<uint8_t> readerFontPointSizes(const SdCardFontRegistry*, const char* family) {
  if (std::strcmp(family,"Book") == 0) return {10, 15};
  return {12, 16, 20};
}
#include "ReaderFontSizes.h"
struct {
  char dictionarySdFontFamilyName[64]{};
  char sdFontFamilyName[32]{};
  uint8_t dictionaryFontPointSize = 0;
} SETTINGS;
""" + methods + r"""
int main() {
  SdCardFontRegistry fonts;
  fonts.families = {{"Book"}, {"Definitions"}, {std::string(64, 'x')}};
  auto families = buildDictionaryFontFamilySetting(fonts);
  assert(families.enumStringValues.size() == 3 && families.valueGetter() == 0);
  assert(buildDictionaryFontSizeSetting(fonts).enumStringValues.size() == 1);
  std::strcpy(SETTINGS.sdFontFamilyName,"Book");
  auto inherited = buildDictionaryFontSizeSetting(fonts);
  inherited.valueSetter(2);
  assert(inherited.valueGetter() == 2 && SETTINGS.dictionaryFontPointSize == 15);
  families.valueSetter(2);
  auto dedicated = buildDictionaryFontSizeSetting(fonts);
  assert(dedicated.valueGetter() == 2 && dedicated.enumStringValues[2] == "16 pt");
  dedicated.valueSetter(3);
  dedicated.valueSetter(250); families.valueSetter(250);
  assert(SETTINGS.dictionaryFontPointSize == 20 && families.valueGetter() == 2);
  fonts.families.clear();
  assert(buildDictionaryFontSizeSetting(fonts).enumStringValues.size() == 1);
  assert(std::strcmp(SETTINGS.dictionarySdFontFamilyName,"Definitions")==0);
  families.valueSetter(0);
  assert(SETTINGS.dictionaryFontPointSize == 0 && !SETTINGS.dictionarySdFontFamilyName[0]);
  assert(std::strcmp(SETTINGS.sdFontFamilyName,"Book")==0);
}
"""
with tempfile.TemporaryDirectory() as directory:
    test = Path(directory) / "font_controls.cpp"
    # Pull in the production nearest-size implementation without the remaining registry functions.
    sizes = (root / "src/ReaderFontSizes.cpp").read_text()
    nearest = sizes[sizes.index("uint8_t snapToNearestPointSize"):sizes.index("bool adjacentReaderFontPointSize")]
    test.write_text(fixture.replace('#include "ReaderFontSizes.h"', nearest))
    executable = test.with_suffix("")
    subprocess.run(["c++", "-std=c++20", test, "-o", executable], check=True)
    subprocess.run([executable], check=True)
print("Dictionary font settings, size inheritance, and missing-font checks passed.")
