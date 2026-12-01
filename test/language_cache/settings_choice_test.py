"""Exercise the settings transaction on successful and failed saves."""
from pathlib import Path
import subprocess
import sys
import tempfile

root, cache, compiler = sys.argv[1:]
root = Path(root)
source = (root / "src/CrossPointSettings.cpp").read_text()
def method(signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]

program = r'''
#include <LanguageCache.h>
#include <cassert>
#include <cstring>
#include <string>
using namespace std;
unsigned getLanguageCount() { return 5; }
struct CrossPointSettings {
  uint8_t language = 0;
  char packLanguageCode[32] = {};
  uint64_t languageCacheGeneration = 0;
  bool canSave = true;
  bool saveToFile() { return canSave; }
  bool saveLanguageChoice(uint8_t, const char*, uint64_t);
};
''' + method("void copyToField(") + "\n" + method("bool CrossPointSettings::saveLanguageChoice(") + r'''
int main() {
  CrossPointSettings settings;
  assert(settings.saveLanguageChoice(1,"CUSTOM",41));
  settings.canSave = false;
  assert(!settings.saveLanguageChoice(2,"NEW",42));
  assert(settings.language == 1 && settings.languageCacheGeneration == 41 && string(settings.packLanguageCode) == "CUSTOM");
  assert(!settings.saveLanguageChoice(3,"",0));
  assert(settings.language == 1 && settings.languageCacheGeneration == 41 && string(settings.packLanguageCode) == "CUSTOM");
  settings.canSave = true;
  assert(!settings.saveLanguageChoice(5, "", 0));
  assert(!settings.saveLanguageChoice(0, nullptr, 1));
  assert(!settings.saveLanguageChoice(0, "../file", 1));
  assert(settings.saveLanguageChoice(2, "", 0));
  assert(settings.language == 2 && settings.languageCacheGeneration == 0 && !settings.packLanguageCode[0]);
}
'''
with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    src, binary = directory / "choice.cpp", directory / "choice"
    src.write_text(program)
    subprocess.run([compiler, "-std=c++20", "-I", root / "lib/LanguageCache", "-I", root / "lib/Memory",
                    src, cache, "-o", binary], check=True)
    subprocess.run([binary], check=True)

    source = (root / "src/activities/settings/LanguageSelectActivity.cpp").read_text()
    (directory / "picker_methods.inc").write_text(method("void LanguageSelectActivity::pickPack(") + "\n" +
                                                  method("void LanguageSelectActivity::showMessage("))
    subprocess.run([compiler, "-std=c++20", "-I", directory, "-I", root / "lib/LanguageCache",
                    "-I", root / "lib/Memory", Path(__file__).with_name("PickerFlow.cpp"), cache, "-o", binary],
                   check=True)
    subprocess.run([binary], check=True)
