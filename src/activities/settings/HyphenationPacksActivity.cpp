#include "HyphenationPacksActivity.h"

#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>

#include "EnumSelectionActivity.h"
#include "HyphenationPackReader.h"
#include "OnlinePackActivity.h"
#include "activities/home/FileBrowserActivity.h"
#include "activities/util/ConfirmationActivity.h"

namespace {
using Result = hyphenation_pack::Result;
Result installFile(const std::string& path, const char* code) {
  auto file = Storage.open(path.c_str());
  if (!file || file.isDirectory()) return Result::Io;
  hyphenation_pack::Input source{&file, file.size(), [](void* ctx, size_t offset, void* bytes, size_t length) {
                                   auto& input = *static_cast<HalFile*>(ctx);
                                   return input.seek(offset) && input.read(bytes, length) == static_cast<int>(length);
                                 }};
  const Result result = hyphenationreader::install(source, code);
  file.close();
  return result;
}
}  // namespace

void HyphenationPacksActivity::onEnter() {
  Activity::onEnter();
  showMenu();
}

void HyphenationPacksActivity::showMenu() {
  if (hyphenationreader::restartRequired()) return showResult(Result::RestartRequired);
  labels[0] = tr(STR_HYPH_INSTALL_SD);
  hyphenation_pack::Entry entry;
  labels[1] = tr(STR_DOWNLOAD);
  size_t count = 2;
  while (count < labels.size() && hyphenationreader::installedAt(count - 2, entry)) {
    labels[count++] = std::string(tr(STR_HYPH_REMOVE)) + " (" + entry.code + ")";
  }
  auto menu = makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_HYPH_PACKS,
                                                       std::span<const std::string>(labels.data(), count), 0);
  if (!menu) return finish();
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    const auto* selection = std::get_if<MenuResult>(&result.data);
    if (result.isCancelled || !selection || selection->action < 0) return finish();
    if (!selection->action) return pickSource();
    if (selection->action == 1) {
      auto online = makeUniqueNoThrow<OnlinePackActivity>(renderer, mappedInput, AssetCatalog::Kind::Hyphenation);
      if (!online) return showResult(Result::Memory);
      return startActivityForResult(std::move(online), [this](const ActivityResult& result) {
        const auto* file = std::get_if<FilePathResult>(&result.data);
        if (result.isCancelled || !file) return showMenu();
        char code[3];
        if (!hyphenationreader::codeFromSourcePath(file->path.c_str(), code)) return showResult(Result::Invalid);
        confirm(file->path, code);
      });
    }
    hyphenation_pack::Entry selected;
    if (!hyphenationreader::installedAt(selection->action - 2, selected)) return showResult(Result::Unavailable);
    confirm({}, selected.code);
  });
}

void HyphenationPacksActivity::pickSource() {
  auto picker = makeUniqueNoThrow<FileBrowserActivity>(renderer, mappedInput, "/.crossink/hyphenation",
                                                       FileBrowserActivity::Mode::PickHyphenation);
  if (!picker) return finish();
  startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
    const auto* file = std::get_if<FilePathResult>(&result.data);
    if (result.isCancelled || !file) return showMenu();
    char code[3];
    if (!hyphenationreader::codeFromSourcePath(file->path.c_str(), code)) return showResult(Result::Invalid);
    confirm(file->path, code);
  });
}

void HyphenationPacksActivity::confirm(std::string path, std::string code) {
  const char* verb = path.empty() ? tr(STR_HYPH_REMOVE) : tr(STR_INSTALL);
  auto dialog =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, std::string(verb) + " (" + code + ")?",
                                              path.empty() ? tr(STR_HYPH_REMOVE_NOTE) : path, tr(STR_CANCEL), verb);
  if (!dialog) return finish();
  startActivityForResult(
      std::move(dialog), [this, path = std::move(path), code = std::move(code)](const ActivityResult& res) {
        if (res.isCancelled) return showMenu();
        showResult(path.empty() ? hyphenationreader::remove(code.c_str()) : installFile(path, code.c_str()));
      });
}

void HyphenationPacksActivity::showResult(Result result) {
  const bool restart = hyphenationreader::restartRequired();
  const char* message = restart ? tr(STR_HYPH_RESTART) : hyphenation_pack::resultName(result);
  if (restart && result == Result::Io) message = tr(STR_HYPH_VERIFY_RESTART);
  if (result == Result::Invalid) message = tr(STR_HYPH_INVALID);
  if (result == Result::Unavailable) message = tr(STR_HYPH_UNAVAILABLE);
  auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_HYPH_PACKS), message, "",
                                                        tr(STR_OK_BUTTON), true);
  if (!dialog) return finish();
  startActivityForResult(std::move(dialog), [this, restart](const ActivityResult&) {
    if (restart) return finish();
    showMenu();
  });
}
