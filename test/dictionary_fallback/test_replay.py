"""Exercise the reader's live and history lookup dispatch with a recording UI."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/activities/reader/DictionaryWordSelectActivity.cpp').read_text()
method = source[source.index('void DictionaryWordSelectActivity::performLookup()'):
                source.index('void DictionaryWordSelectActivity::loop()')]
ids = ', '.join(sorted(set(re.findall(r'StrId::(STR_\w+)', method))))
code = r'''
#include <cassert>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include "LookupHistory.h"
enum class StrId { IDS };
struct { const char* dictionaryName = "preferred"; } SETTINGS;
namespace DictionaryRegistry {
bool resolveBasePath(const char* name, std::string& path) { path = name; return true; }
}
namespace lookuphistory {
int writes = 0;
bool append(const std::string&, const std::string&, Status status, const std::string&) {
  assert(status == Status::NotFound);
  ++writes;
  return true;
}
}
struct Dictionary {
  enum class IndexResult { Ok, ReadError, LowMemory };
  enum class LookupResult { Found, NotFound, LowMemory, Decompress, ReadError };
  std::string active;
  bool allowFallback = false;
  unsigned lookups = 0;
  bool open(const char* name) { active = name; return true; }
  bool openRecordedSource(const std::string& name) { active = name; return name != "gone"; }
  bool needsIndex() const { return false; }
  bool buildIndex(void (*)(void*), void*, IndexResult*) { return true; }
  const std::string& sourcePath() const { return active; }
  bool definitionsAreHtml() const { return false; }
  bool lookupFrom(const std::string& path, const char* word, std::string&, std::string&, LookupResult& state, bool fallback) {
    assert(path == active);
    ++lookups; allowFallback = fallback;
    state = std::string(word) == "missing" ? LookupResult::NotFound : LookupResult::Found;
    return state == LookupResult::Found;
  }
};
struct ActivityResult {};
struct RenderLock { RenderLock() {} };
unsigned long millis() { return 1; }
void indexBuildYield(void*) {}
#define LOG_ERR(...)
struct DictionaryDefinitionActivity {
  static inline std::string nestedPrimary;
  static inline int displayed = 0;
  static inline bool record = false;
  template<class... Args> explicit DictionaryDefinitionActivity(Args&&...) {}
  bool enableLookup(Dictionary&, std::string&&, std::string&& primary, std::string&& cache, bool recordInitial) {
    assert(cache == "book");
    nestedPrimary = primary; ++displayed; record = recordInitial; return true;
  }
};
template<class T, class... Args> auto makeUniqueNoThrow(Args&&... args) { return std::make_unique<T>(std::forward<Args>(args)...); }
struct DictionaryWordSelectActivity {
  enum class Popup { None, Busy, NotFound, Error };
  Popup popup{}; StrId popupMsg{}; unsigned long popupTime = 0;
  Dictionary dict;
  std::optional<std::string> replaySource;
  bool dictOpenOk = false, dictOpenAttempted = false, dictNeedsIndex = false;
  std::string lookupText = "word", cachePath = "book";
  std::unique_ptr<int> page; int renderer{}, mappedInput{};
  void requestUpdate() {} void requestUpdateAndWait() {} void finish() {}
  void setResult(ActivityResult) {}
  template<class F> void startActivityForResult(std::unique_ptr<DictionaryDefinitionActivity>, F) {}
  void performLookup();
};
'''.replace(' IDS ', ' ' + ids + ' ') + method + r'''
int main() {
  using Viewer = DictionaryDefinitionActivity;
  for (auto replay : {std::optional<std::string>{}, std::optional<std::string>{""}, std::optional<std::string>{"secondary"}}) {
    DictionaryWordSelectActivity a;
    a.replaySource = replay; a.performLookup();
    const bool exact = replay && !replay->empty();
    assert(a.dict.active == (exact ? "secondary" : "preferred"));
    assert(a.dict.allowFallback == !exact && Viewer::record == !replay && Viewer::nestedPrimary == "preferred");
    DictionaryWordSelectActivity miss;
    miss.replaySource = replay; miss.lookupText = "missing";
    const int writes = lookuphistory::writes;
    miss.performLookup();
    assert(miss.popup == DictionaryWordSelectActivity::Popup::NotFound && lookuphistory::writes - writes == !replay);
  }
  DictionaryWordSelectActivity removed; removed.replaySource = "gone"; removed.performLookup();
  assert(removed.popupMsg == StrId::STR_LOOKUP_SOURCE_UNAVAILABLE && removed.dict.lookups == 0 && Viewer::displayed == 3);
}
'''
with tempfile.TemporaryDirectory() as directory:
    fixture = Path(directory) / 'replay.cpp'
    fixture.write_text(code)
    executable = fixture.with_suffix('')
    subprocess.run(['c++', '-std=c++20', '-I', str(root / 'src/util'), str(fixture), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print('Live, legacy, exact-source, missing-source, and history miss routes passed.')
