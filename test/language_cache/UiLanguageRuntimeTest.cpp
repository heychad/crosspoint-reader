#include <I18n.h>
#include <UiLanguagePacks.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

int main(int argc, char** argv) {
  if (argc != 4 && argc != 5) return 2;
  const auto gen = std::strtoull(argv[2], nullptr, 10);
  I18N.setLanguage(I18n::languageFromCode(argv[1]));
  uilanguagepacks::begin(argv[1], gen);
  const std::string initial = tr(STR_SETTINGS_TITLE);
  std::printf("%s\n%s\n%s\n", I18N.usingPack() ? uilanguagepacks::mounted()->name : "builtin", initial.c_str(),
              tr(STR_INSTALL));
  if (argc == 5) {
    const auto image = std::filesystem::path(std::getenv("CROSSINK_TEST_SD")) / ".crosspoint/asset-cache.bin";
    if (std::strcmp(argv[4], "detach") == 0)
      std::filesystem::remove(image);
    else
      std::filesystem::copy_file(argv[4], image, std::filesystem::copy_options::overwrite_existing);
  }
  if (std::strcmp(argv[3], "-")) {
    language_cache::Installed pack;
    language_cache::Metadata meta;
    auto result = uilanguagepacks::inspectFile(argv[3], meta);
    const char* expected = std::getenv("PACK_EXPECTED");
    if (result == language_cache::Result::Ok)
      result = uilanguagepacks::installFile(argv[3], expected ? expected : meta.code, pack);
    std::printf("%s\n%llu\n", language_cache::resultName(result), static_cast<unsigned long long>(pack.generation));
    if (result == language_cache::Result::Ok &&
        uilanguagepacks::installFile(argv[3], meta.code, pack) != language_cache::Result::RestartRequired)
      return 1;
  }
  if (initial != tr(STR_SETTINGS_TITLE)) return 1;
  const char* prior = tr(STR_SETTINGS_TITLE);
  I18N.setLanguage(Language::EN);
  return initial == prior && !I18N.usingPack() && !std::strcmp(tr(STR_SETTINGS_TITLE), "Settings") ? 0 : 1;
}
