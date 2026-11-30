"""Exercise the per-book font picker with a small SD font registry."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
activity = root / "src/activities/reader/BookDictionaryFontSelectActivity"
header = activity.with_suffix(".h").read_text().split('#include "activities/UiListActivity.h"')[1]
source = activity.with_suffix(".cpp").read_text()
begin = source.index("BookDictionaryFontSelectActivity::BookDictionaryFontSelectActivity")
end = source.index("void BookDictionaryFontSelectActivity::buildScreen")

harness = r'''
#include <cassert>
#include <string>
#include <vector>
#include <cstring>
#include <cstdint>
#include "personalization/CrossInkFontName.h"
#define tr(label) #label
struct GfxRenderer {};
struct MappedInputManager {};
struct UiScreen {};
struct RenderLock { template<class T> explicit RenderLock(T&) {} };
struct BookDictionaryFontResult { std::string family; uint8_t size; };
namespace freeink::ui { struct ListItem { const char* label; int actionValue; }; }
struct UiListActivity {
  UiListActivity(const char*, GfxRenderer&, MappedInputManager&) {}
  virtual void onEnter() {}
  virtual int listCount() const = 0;
  virtual const char* headerTitle() const = 0;
  virtual void buildScreen(UiScreen&) = 0;
  virtual void activateIndex(int) = 0;
  struct { int index = -1; void reset(int value) { index = value; } } nav;
  BookDictionaryFontResult result;
  bool finished = false;
  void finish() { finished = true; }
  void setResult(BookDictionaryFontResult value) { result = value; }
};
struct {
  char dictionarySdFontFamilyName[64] = "Global";
  char sdFontFamilyName[32] = "Reader";
  uint8_t dictionaryFontPointSize = 17;
  bool pinned = false;
  const bool* bookDictionaryFontDefaults() const { return pinned ? &pinned : nullptr; }
} SETTINGS;
struct Family { std::string name; };
struct Registry {
  std::vector<Family> families = {{"Global"}, {"Reader"}, {"../invalid"}};
  const auto& getFamilies() const { return families; }
  const Family* findFamily(const char* name) const {
    for (auto& family : families) if (family.name == name) return &family;
    return nullptr;
  }
};
struct { Registry fonts; void refreshIfDirty() {} Registry& registry(){ return fonts; } } sdFontSystem;
std::vector<uint8_t> readerFontPointSizes(const Registry*, const char*) { return {17, 22}; }
''' + header + source[begin:end] + r'''
void BookDictionaryFontSelectActivity::buildScreen(UiScreen&) {}
int main() {
  GfxRenderer renderer;
  MappedInputManager input;
  auto makePicker = [&](bool size) {
    BookDictionaryFontSelectActivity picker(renderer, input, size);
    picker.onEnter();
    return picker;
  };
  auto family = makePicker(false);
  UiListActivity& list = family;
  assert(list.listCount() == 3 && list.nav.index == 0);
  list.activateIndex(3);
  assert(!list.finished);
  list.activateIndex(2);
  assert(list.finished && list.result.family == "Reader" && list.result.size == 17);

  SETTINGS.pinned = true;
  auto size = makePicker(true);
  UiListActivity& sizes = size;
  assert(sizes.nav.index == 1 && sizes.listCount() == 3);
  sizes.activateIndex(0);
  assert(sizes.result.family == "Global" && sizes.result.size == 0);

  strcpy(SETTINGS.dictionarySdFontFamilyName, "Missing");
  auto missing = makePicker(false);
  UiListActivity& unavailable = missing;
  assert(unavailable.nav.index == 3);
  unavailable.activateIndex(3);
  assert(!unavailable.finished);
  unavailable.activateIndex(0);
  assert(unavailable.finished && unavailable.result.family.empty());

  SETTINGS.pinned = false;
  SETTINGS.dictionarySdFontFamilyName[0] = 0;
  auto reader = makePicker(true);
  UiListActivity& inherited = reader;
  assert(inherited.nav.index == 0);
  inherited.activateIndex(2);
  assert(inherited.result.family == "Reader" && inherited.result.size == 22);
  inherited.activateIndex(0);
  assert(inherited.result.family.empty() && inherited.result.size == 0);
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp = Path(directory) / "picker.cpp"
    exe = cpp.with_suffix("")
    cpp.write_text(harness)
    subprocess.run(["c++", "-std=c++17", "-I", str(root / "src"), str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("Per-book dictionary family and size picker checks passed.")
