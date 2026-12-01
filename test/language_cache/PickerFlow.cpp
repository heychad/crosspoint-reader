#include <HalStorage.h>
#include <LanguageCache.h>
#include <Memory.h>
#include <UiLanguageCatalog.h>

#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <span>
#include <string>
#include <variant>

#define tr(key) #key
struct FilePathResult {
  std::string path;
};
struct MenuResult {
  int action;
};
struct ActivityResult {
  bool isCancelled;
  std::variant<std::monostate, FilePathResult, MenuResult> data;
};
struct Actor {
  virtual ~Actor() = default;
};
namespace AssetCatalog {
enum class Kind { Translation };
}
struct OnlinePackActivity : Actor {
  OnlinePackActivity(int, int, AssetCatalog::Kind kind) { assert(kind == AssetCatalog::Kind::Translation); }
};
struct FileBrowserActivity : Actor {
  enum class Mode { PickLanguage };
  FileBrowserActivity(int, int, const char* directory, Mode mode) {
    assert(std::string(directory) == language_cache::DIRECTORY && mode == Mode::PickLanguage);
  }
};
enum class StrId { STR_UI_PACK_FILE };
struct EnumSelectionActivity : Actor {
  std::span<const char* const> labels;
  EnumSelectionActivity(int, int, StrId, std::span<const char* const> options, int) : labels(options) {}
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
bool replaced = false;
language_cache::Result inspectFile(const char* path, language_cache::Metadata& m) {
  if (!std::string(path).ends_with("/custom.yaml") && !std::string(path).ends_with("/CUSTOM.yaml"))
    return language_cache::Result::Invalid;
  std::strcpy(m.name, "Test language");
  std::strcpy(m.code, replaced ? "NEW" : "CUSTOM");
  return language_cache::Result::Ok;
}
language_cache::Result installFile(const char* path, const char* code, language_cache::Installed& pack) {
  assert(std::string(path).ends_with("/custom.yaml") && std::string(code) == "CUSTOM");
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
  std::unique_ptr<uilanguagepacks::Catalog> catalog;
  void downloadPack();
  void choosePack();
  void pickPack();
  void confirmPack(std::string path, const char* expectedCode);
  void offerFileBrowser(const char* reason);
  void showMessage(const char*);
};
#include "picker_methods.inc"
int main(int argc, char**) {
  if (argc == 2) {
    uilanguagepacks::Catalog catalog;
    if (catalog.discover() != language_cache::Result::Ok) return 1;
    for (size_t i = 0; i < catalog.count; ++i) {
      const auto& row = catalog.rows[i];
      if (row.duplicate) return 1;
      std::printf("%s\t%s\n", catalog.labels[i], catalog.text + row.filename);
    }
    return 0;
  }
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

  screen.downloadPack();
  assert(dynamic_cast<OnlinePackActivity*>(screen.child.get()));
  screen.reply({true, {}});
  screen.downloadPack();
  screen.reply({false, FilePathResult{"/cache/CUSTOM.yaml"}});
  assert(screen.message() == "Test language (CUSTOM)");
  screen.reply({true, {}});
  uilanguagepacks::replaced = true;
  screen.downloadPack();
  screen.reply({false, FilePathResult{"/cache/CUSTOM.yaml"}});
  assert(screen.message() == "STR_UI_PACK_CHANGED");
  screen.reply({false, {}});
  uilanguagepacks::replaced = false;
  assert(SETTINGS.saves == 2 && uilanguagepacks::installs == 2);

  auto directory = std::filesystem::path(std::getenv("CROSSINK_TEST_SD")) / ".crossink/languages";
  screen.choosePack();
  assert(dynamic_cast<FileBrowserActivity*>(screen.child.get()));
  screen.reply({true, {}});
  std::filesystem::create_directories(directory);
  auto source = [](const char* code, const char* name) {
    return std::string("_language_code: \"") + code + "\"\n_language_name: \"" + name +
           "\"\nSTR_SETTINGS_TITLE: \"Test\"\n";
  };
  std::ofstream(directory / "custom.yaml") << source("CUSTOM", "Test language");
  std::ofstream(directory / "hash.yaml") << source("AAA", "A language");
  std::ofstream(directory / "._hash.yaml") << source("CUSTOM", "Ignored");
  std::ofstream(directory / "bad.yaml") << "Malformed YAML";
  std::filesystem::create_directory(directory / "folder.yaml");
  screen.choosePack();
  auto labels = dynamic_cast<EnumSelectionActivity&>(*screen.child).labels;
  assert(labels.size() == 3 && std::string(labels[0]) == "A language (AAA)" &&
         std::string(labels[1]) == "Test language (CUSTOM)" && std::string(labels[2]) == "STR_BROWSE_FILES");
  screen.reply({false, MenuResult{1}});
  assert(screen.message() == "Test language (CUSTOM)");
  screen.reply({true, {}});
  screen.choosePack();
  uilanguagepacks::replaced = true;
  screen.reply({false, MenuResult{1}});
  assert(screen.message() == "STR_UI_PACK_CHANGED");
  screen.reply({false, {}});
  uilanguagepacks::replaced = false;
  std::ofstream(directory / "second.yaml") << source("CUSTOM", "Another edition");
  screen.choosePack();
  screen.reply({false, MenuResult{1}});
  assert(screen.message() == "STR_UI_PACK_DUPLICATE");
  screen.reply({false, {}});
  assert(dynamic_cast<FileBrowserActivity*>(screen.child.get()));
  screen.reply({true, {}});
  assert(uilanguagepacks::installs == 2 && SETTINGS.saves == 2);
  HalFile::failRead = true;
  screen.choosePack();
  assert(screen.message() == "read/write failed");
  screen.reply({true, {}});
  HalFile::failRead = false;
  for (int i = 0; i < 65; ++i) std::ofstream(directory / (std::to_string(i) + ".yaml")) << source("OTHER", "Another");
  screen.choosePack();
  assert(screen.message() == "STR_UI_PACK_CATALOG_LIMIT");
  screen.reply({false, {}});
  assert(dynamic_cast<FileBrowserActivity*>(screen.child.get()));
  screen.reply({true, {}});
}
