#include <LanguageCache.h>
#include <Memory.h>

#include <cassert>
#include <cstring>
#include <functional>
#include <string>
#include <variant>

#define tr(key) #key
struct FilePathResult {
  std::string path;
};
struct ActivityResult {
  bool isCancelled;
  std::variant<std::monostate, FilePathResult> data;
};
struct Actor {
  virtual ~Actor() = default;
};
struct FileBrowserActivity : Actor {
  enum class Mode { PickLanguage };
  FileBrowserActivity(int, int, const char* directory, Mode mode) {
    assert(std::string(directory) == language_cache::DIRECTORY && mode == Mode::PickLanguage);
  }
};
struct ConfirmationActivity : Actor {
  std::string message;
  ConfirmationActivity(int, int, const char*, std::string body, const char*, const char*, bool = false)
      : message(std::move(body)) {}
};
struct I18n {
  static int languageFromCode(const char* code) {
    assert(std::strcmp(code, "CUSTOM") == 0);
    return 0;
  }
};
struct {
  bool canSave = true;
  int saves = 0;
  bool saveLanguageChoice(uint8_t lang, const char* code, uint64_t generation) {
    assert(lang == 0 && std::string(code) == "CUSTOM" && generation == 7);
    ++saves;
    return canSave;
  }
} SETTINGS;
namespace uilanguagepacks {
int installs = 0;
language_cache::Result inspectFile(const char* path, language_cache::Metadata& m) {
  if (std::strcmp(path, "/custom.yaml")) return language_cache::Result::Invalid;
  std::strcpy(m.name, "Test language");
  std::strcpy(m.code, "CUSTOM");
  return language_cache::Result::Ok;
}
language_cache::Result installFile(const char* path, const char* code, language_cache::Installed& pack) {
  assert(std::string(path) == "/custom.yaml" && std::string(code) == "CUSTOM");
  ++installs;
  std::strcpy(pack.metadata.code, "CUSTOM");
  pack.generation = 7;
  return language_cache::Result::Ok;
}
}  // namespace uilanguagepacks
struct LanguageSelectActivity {
  int renderer = 0, mappedInput = 0;
  bool finished = false;
  std::unique_ptr<Actor> child;
  std::function<void(const ActivityResult&)> callback;
  void startActivityForResult(std::unique_ptr<Actor> next, std::function<void(const ActivityResult&)> fn) {
    child = std::move(next);
    callback = std::move(fn);
  }
  void reply(const ActivityResult& result) {
    auto fn = std::move(callback);
    child.reset();
    fn(result);
  }
  void finish() { finished = true; }
  const std::string& message() const { return dynamic_cast<ConfirmationActivity&>(*child).message; }
  void pickPack();
  void showMessage(const char*);
};
#include "picker_methods.inc"
int main() {
  LanguageSelectActivity screen;
  screen.pickPack();
  screen.reply({true, {}});
  assert(!screen.child && !uilanguagepacks::installs && !SETTINGS.saves);
  screen.pickPack();
  screen.reply({false, FilePathResult{"/wrong.yaml"}});
  assert(screen.message() == "invalid language file" && !SETTINGS.saves);
  screen.reply({false, {}});
  screen.pickPack();
  screen.reply({false, FilePathResult{"/custom.yaml"}});
  assert(screen.message() == "Test language (CUSTOM)");
  screen.reply({true, {}});
  assert(!uilanguagepacks::installs);
  for (bool canSave : {false, true}) {
    SETTINGS.canSave = canSave;
    screen.pickPack();
    screen.reply({false, FilePathResult{"/custom.yaml"}});
    screen.reply({false, {}});
    assert(screen.message() == (canSave ? "STR_UI_PACK_RESTART" : "STR_UI_PACK_SAVE_FAILED"));
    screen.reply({false, {}});
  }
  assert(SETTINGS.saves == 2 && uilanguagepacks::installs == 2 && screen.finished);
}
