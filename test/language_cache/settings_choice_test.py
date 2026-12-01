"""Exercise the settings transaction on successful and failed saves."""
from pathlib import Path
import json
import os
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
    (directory / "picker_methods.inc").write_text("\n".join(
        method("void LanguageSelectActivity::" + name + "(")
        for name in ("downloadPack", "choosePack", "pickPack", "confirmPack", "offerFileBrowser", "showMessage")))
    subprocess.run([compiler, "-std=c++20", "-DSIMULATOR", "-I", directory, "-I", root / "src",
                    "-I", root / "test/asset_cache_storage/stubs", "-I", root / "lib/hal",
                    "-I", root / "lib/LanguageCache", "-I", root / "lib/Memory",
                    Path(__file__).with_name("PickerFlow.cpp"), root / "src/UiLanguageCatalog.cpp",
                    cache, "-o", binary], check=True)
    subprocess.run([binary], check=True, env={**os.environ, "CROSSINK_TEST_SD": str(directory)})

    sys.path.insert(0, str(root / "scripts"))
    from generate_language_template import generate
    artifacts = generate("catalog-test", "1" * 40)
    card = directory / "export-card"
    packs = card / ".crossink/languages"
    packs.mkdir(parents=True)
    expected = []
    for language in json.loads(artifacts["language-template.json"])["languages"]:
        if "translation" not in language:
            continue
        rel = language["translation"]["filename"]
        filename = Path(rel).name
        (packs / filename).write_bytes(artifacts[rel])
        expected.append(f'{language["name"]} ({language["code"]})\t{filename}')
    rows = subprocess.check_output([binary, "--catalog"], text=True, env={**os.environ, "CROSSINK_TEST_SD": str(card)})
    assert rows.splitlines() == sorted(expected)
