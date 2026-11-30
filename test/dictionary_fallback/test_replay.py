"""Exercise the reader's live and history lookup dispatch with a recording UI."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/activities/reader/DictionaryWordSelectActivity.cpp').read_text()
method = source[source.index('bool DictionaryWordSelectActivity::offerSuggestions'):
                source.index('void DictionaryWordSelectActivity::loop()')]
ids = ', '.join(sorted(set(re.findall(r'StrId::(STR_\w+)', method))))
back_input = (root / 'src/activities/reader/DictionaryBackInput.h').read_text().split('class DictionaryBackInput', 1)[1]
code = r'''
#include <cassert>
#include <cstdint>
#include <memory>
#include <functional>
#include <variant>
#include <optional>
#include <string>
#include <utility>
#include "LookupHistory.h"
#include "DictionaryCancel.h"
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
unsigned long fakeTime = 0;
unsigned long millis() { return fakeTime; }
struct MappedInputManager {
  enum class Button { Back };
  bool nextBack = false, released = false;
  bool wasReleased(Button) const { return released; }
  void update(bool defer) { assert(defer); released = nextBack; nextBack = false; }
};
class DictionaryBackInput BACK_INPUT
struct Dictionary {
  enum class IndexResult { Cancelled, Ok, ReadError, LowMemory };
  enum class LookupResult { Cancelled, Found, NotFound, LowMemory, Decompress, ReadError };
  std::string active;
  bool allowFallback = false;
  unsigned lookups = 0;
  bool open(const char* name) { active = name; return true; }
  bool openRecordedSource(const std::string& name) { active = name; return name != "gone"; }
  bool needsIndex() const { return false; }
  bool buildIndex(void (*)(void*), void*, IndexResult*, DictionaryCancel*) { return true; }
  const std::string& sourcePath() const { return active; }
  bool definitionsAreHtml() const { return false; }
  bool lookupFrom(const std::string& path, const char* word, std::string&, std::string&, LookupResult& state, bool fallback, DictionaryCancel* cancel) {
    fakeTime += 12;
    if (DictionaryCancel::poll(cancel)) { state = LookupResult::Cancelled; return false; }
    assert(path == active);
    ++lookups; allowFallback = fallback;
    state = std::string(word) == "missing" ? LookupResult::NotFound : LookupResult::Found;
    return state == LookupResult::Found;
  }
};
struct WordResult { std::string word; };
struct ActivityResult { bool isCancelled = false; std::variant<std::monostate, WordResult> data; };
struct DictionarySuggestionsActivity {
  static inline auto result = Dictionary::LookupResult::NotFound;
  static inline int calls = 0;
  template<class R, class I> static auto prepare(R&, I&, Dictionary&, const std::string& primary,
      const std::string& word, Dictionary::LookupResult& status) {
    assert(primary == "preferred" && word == "missing"); ++calls;
    status = result;
    return result == Dictionary::LookupResult::Found ? std::make_unique<DictionarySuggestionsActivity>() : nullptr;
  }
};
struct RenderLock { RenderLock() {} };

void indexBuildYield(void*) {}
#define LOG_ERR(...)
struct DictionaryDefinitionActivity {
  static inline std::string nestedPrimary;
  static inline int displayed = 0;
  static inline bool record = false, suggested = false;
  template<class... Args> explicit DictionaryDefinitionActivity(Args&&...) {}
  bool enableLookup(Dictionary&, std::string&&, std::string&& primary, std::string&& cache, bool recordInitial, bool suggestion) {
    suggested = suggestion;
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
  std::unique_ptr<int> page; int renderer{}; MappedInputManager mappedInput; bool finished = false, wasCancelled = false;
  void requestUpdate() {} void requestUpdateAndWait() {} void finish() { finished = true; }
  void setResult(ActivityResult result) { wasCancelled = result.isCancelled; }
  template<class F> void startActivityForResult(std::unique_ptr<DictionaryDefinitionActivity>, F) {}
  bool suggestionChosen = false, lookupPending = false;
  std::function<void(const ActivityResult&)> callback;
  template<class F> void startActivityForResult(std::unique_ptr<DictionarySuggestionsActivity>, F f) { callback = f; }
  bool offerSuggestions(const std::string&, Dictionary::LookupResult&);
  void performLookup();
};
'''.replace('BACK_INPUT', back_input).replace(' IDS ', ' ' + ids + ' ') + method + r'''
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
  using List = DictionarySuggestionsActivity;
  const int writes = lookuphistory::writes;
  DictionaryWordSelectActivity aborted;
  aborted.mappedInput.nextBack = true; aborted.lookupText = "missing";
  aborted.performLookup();
  assert(aborted.finished && aborted.wasCancelled && writes == lookuphistory::writes && !aborted.callback);
  assert(List::calls == 2);
  List::result = Dictionary::LookupResult::Found;
  DictionaryWordSelectActivity chosen; chosen.lookupText = "missing"; chosen.performLookup();
  assert(chosen.callback && writes == lookuphistory::writes);
  chosen.callback({false, WordResult{"bird"}}); assert(chosen.lookupPending);
  chosen.performLookup(); assert(Viewer::suggested && Viewer::record);
  DictionaryWordSelectActivity cancelled; cancelled.lookupText = "missing"; cancelled.performLookup();
  cancelled.callback({true, {}});
  assert(cancelled.popup == DictionaryWordSelectActivity::Popup::NotFound && !cancelled.lookupPending);
  assert(writes == lookuphistory::writes);
  DictionaryWordSelectActivity stale; stale.lookupText = "missing"; stale.performLookup();
  const int prompts = List::calls;
  stale.callback({false, WordResult{"missing"}}); stale.performLookup();
  assert(List::calls == prompts && writes + 1 == lookuphistory::writes);
  List::result = Dictionary::LookupResult::ReadError;
  DictionaryWordSelectActivity failed; failed.lookupText = "missing"; failed.performLookup();
  assert(!failed.callback && failed.popupMsg == StrId::STR_DICT_READ_FAILED && writes + 1 == lookuphistory::writes);
}
'''
with tempfile.TemporaryDirectory() as directory:
    fixture = Path(directory) / 'replay.cpp'
    fixture.write_text(code)
    executable = fixture.with_suffix('')
    subprocess.run(['c++', '-std=c++20', '-I', str(root / 'src/util'), str(fixture), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print('Live, legacy, exact-source, missing-source, and history miss routes passed.')
