#include <HyphenationPack.h>

#include <array>
#include <cassert>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <variant>
#include <vector>

#define tr(key) #key
enum class StrId { STR_HYPH_PACKS };
struct GfxRenderer {};
struct MappedInputManager {};
struct MenuResult {
  int action;
};
struct FilePathResult {
  std::string path;
};
struct ActivityResult {
  bool isCancelled;
  std::variant<std::monostate, MenuResult, FilePathResult> data;
};
struct Activity;
std::unique_ptr<Activity> child;
std::function<void(const ActivityResult&)> reply;
bool finished = false;
struct Activity {
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  Activity(std::string, GfxRenderer& r, MappedInputManager& i) : renderer(r), mappedInput(i) {}
  virtual ~Activity() = default;
  virtual void onEnter() {}
  void finish() { finished = true; }
  void startActivityForResult(std::unique_ptr<Activity> activity, std::function<void(const ActivityResult&)> callback) {
    child = std::move(activity);
    reply = std::move(callback);
  }
};
struct EnumSelectionActivity : Activity {
  std::span<const std::string> rows;
  EnumSelectionActivity(GfxRenderer& r, MappedInputManager& i, StrId, std::span<const std::string> rows, int)
      : Activity("", r, i), rows(rows) {}
};
struct FileBrowserActivity : Activity {
  enum class Mode { PickHyphenation };
  FileBrowserActivity(GfxRenderer& r, MappedInputManager& i, const std::string& path, Mode) : Activity("", r, i) {
    assert(path == "/.crossink/hyphenation");
  }
};
namespace AssetCatalog {
enum class Kind { Hyphenation };
}
struct OnlinePackActivity : Activity {
  OnlinePackActivity(GfxRenderer& r, MappedInputManager& i, AssetCatalog::Kind kind) : Activity("", r, i) {
    assert(kind == AssetCatalog::Kind::Hyphenation);
  }
};
struct ConfirmationActivity : Activity {
  bool only;
  ConfirmationActivity(GfxRenderer& r, MappedInputManager& i, std::string, std::string, std::string, std::string,
                       bool only = false)
      : Activity("", r, i), only(only) {}
};
template <typename T, typename... Args>
auto makeUniqueNoThrow(Args&&... args) {
  return std::make_unique<T>(std::forward<Args>(args)...);
}
struct HalFile {
  explicit operator bool() const { return true; }
  bool isDirectory() const { return false; }
  size_t size() const { return 20; }
  bool seek(size_t offset) { return offset == 3; }
  int read(void*, size_t len) { return int(len); }
  void close() {}
};
struct {
  HalFile open(const char*) { return {}; }
} Storage;
namespace hyphenation_pack {
const char* resultName(Result) { return "status"; }
}  // namespace hyphenation_pack
namespace hyphenationreader {
int installs = 0, removals = 0;
bool pending = false;
bool restartRequired() { return pending; }
bool installedAt(size_t index, hyphenation_pack::Entry& entry) {
  if (index != 0) return false;
  std::memcpy(entry.code, "de", 3);
  return true;
}
bool codeFromSourcePath(const char* path, char (&code)[3]) {
  if (std::strcmp(path, "/hyph-da.cphyph")) return false;
  std::memcpy(code, "da", 3);
  return true;
}
hyphenation_pack::Result install(hyphenation_pack::Input input, const char* code) {
  char buf[3];
  assert(std::string(code) == "da" && input.read(input.context, 3, buf, 3));
  ++installs;
  pending = true;
  return hyphenation_pack::Result::Ok;
}
hyphenation_pack::Result remove(const char* code) {
  assert(std::string(code) == "de");
  ++removals;
  pending = true;
  return hyphenation_pack::Result::Ok;
}
}  // namespace hyphenationreader
#include "settings.inc"
void answer(ActivityResult result) {
  auto callback = std::move(reply);
  child.reset();
  callback(result);
}
template <typename T>
T& screen() {
  auto* active = dynamic_cast<T*>(child.get());
  assert(active);
  return *active;
}
int main() {
  GfxRenderer renderer;
  MappedInputManager input;
  HyphenationPacksActivity page(renderer, input);
  page.onEnter();
  assert(screen<EnumSelectionActivity>().rows.size() == 3);
  answer({false, MenuResult{0}});
  screen<FileBrowserActivity>();
  answer({true, {}});
  screen<EnumSelectionActivity>();
  answer({false, MenuResult{0}});
  answer({false, FilePathResult{"/bad.cphyph"}});
  assert(screen<ConfirmationActivity>().only);
  answer({false, {}});
  answer({false, MenuResult{0}});
  answer({false, FilePathResult{"/hyph-da.cphyph"}});
  assert(!screen<ConfirmationActivity>().only);
  answer({true, {}});
  answer({false, MenuResult{1}});
  screen<OnlinePackActivity>();
  answer({true, {}});
  screen<EnumSelectionActivity>();
  answer({false, MenuResult{1}});
  answer({false, FilePathResult{"/hyph-da.cphyph"}});
  assert(!screen<ConfirmationActivity>().only);
  answer({true, {}});
  answer({false, MenuResult{2}});
  assert(!screen<ConfirmationActivity>().only);
  answer({true, {}});
  assert(!hyphenationreader::installs && !hyphenationreader::removals && !finished);
  answer({false, MenuResult{0}});
  answer({false, FilePathResult{"/hyph-da.cphyph"}});
  answer({false, {}});
  assert(hyphenationreader::installs == 1 && screen<ConfirmationActivity>().only);
  answer({false, {}});
  assert(finished);
  finished = false;
  page.onEnter();
  assert(screen<ConfirmationActivity>().only);
  answer({false, {}});
  assert(finished);
  finished = false;
  hyphenationreader::pending = false;
  page.onEnter();
  answer({false, MenuResult{2}});
  answer({false, {}});
  assert(hyphenationreader::removals == 1 && screen<ConfirmationActivity>().only);
  answer({false, {}});
  assert(finished);
}
