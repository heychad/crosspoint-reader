#include "LanguageSelectActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#include "CrossPointSettings.h"
#include "EnumSelectionActivity.h"
#include "I18nKeys.h"
#include "MappedInputManager.h"
#include "OnlinePackActivity.h"
#include "UiLanguagePacks.h"
#include "activities/home/FileBrowserActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

LanguageSelectActivity::LanguageSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("LanguageSelect", renderer, mappedInput) {}

void LanguageSelectActivity::onEnter() {
  UiListActivity::onEnter();

  // Open on the current language, which may sit past the first page; the first
  // screen build pulls the viewport to it (ListNav follow-on-build).
  const auto currentLang = static_cast<uint8_t>(I18N.getLanguage());
  const auto* begin = std::begin(SORTED_LANGUAGE_INDICES);
  const auto* end = std::end(SORTED_LANGUAGE_INDICES);
  const auto* it = std::find(begin, end, currentLang);
  nav.selected = (it != end) ? static_cast<int>(std::distance(begin, it)) : 0;

  // Built once here rather than every buildScreen() call: labels are static,
  // and the "Selected" marker can't go stale mid-visit since activateIndex()
  // finishes the activity immediately on selection.
  hasActivePack = I18N.usingPack();
  for (int i = 0; i < builtinCount; ++i) {
    fui::ListItem item;
    item.label = I18N.getLanguageName(static_cast<Language>(SORTED_LANGUAGE_INDICES[i]));
    if (!hasActivePack && SORTED_LANGUAGE_INDICES[i] == currentLang) {
      item.value = tr(STR_SELECTED);
    }
    item.actionValue = static_cast<int16_t>(i);
    rowItems[i] = item;
  }
  if (hasActivePack) {
    rowItems[builtinCount].label = uilanguagepacks::mounted()->name;
    rowItems[builtinCount].value = tr(STR_SELECTED);
    rowItems[builtinCount].actionValue = builtinCount;
    nav.selected = builtinCount;
  }
  const int installRow = listCount() - 2;
  rowItems[installRow].label = tr(STR_HYPH_INSTALL_SD);
  rowItems[installRow].actionValue = installRow;
  rowItems[installRow + 1].label = tr(STR_DOWNLOAD);
  rowItems[installRow + 1].actionValue = installRow + 1;
}

const char* LanguageSelectActivity::headerTitle() const { return tr(STR_LANGUAGE); }

void LanguageSelectActivity::activateIndex(const int index) {
  // The activated row leaves this screen; a lingering flash would gray an
  // unrelated element on the next render.
  app.clearTapFlash();
  nav.selected = index;
  if (index < 0 || index >= listCount()) return;
  if (index == listCount() - 2) return choosePack();
  if (index == listCount() - 1) return downloadPack();
  if (index == builtinCount) return finish();
  const uint8_t langIndex = SORTED_LANGUAGE_INDICES[index];

  if (!SETTINGS.saveLanguageChoice(langIndex, "", 0)) return showMessage(tr(STR_UI_PACK_SAVE_FAILED));
  {
    RenderLock lock(*this);
    I18N.setLanguage(static_cast<Language>(langIndex));
  }

  // Return to previous page
  finish();
}

void LanguageSelectActivity::downloadPack() {
  auto online = makeUniqueNoThrow<OnlinePackActivity>(renderer, mappedInput, AssetCatalog::Kind::Translation);
  if (!online) return showMessage(tr(STR_MEMORY_ERROR));
  startActivityForResult(std::move(online), [this](const ActivityResult& result) {
    const auto* file = std::get_if<FilePathResult>(&result.data);
    if (result.isCancelled || !file) return;
    // The store names the file with the selected catalog code. Bind the confirmation to that selection.
    const auto start = file->path.rfind('/');
    if (start == std::string::npos || !file->path.ends_with(".yaml") || file->path.size() <= start + 6)
      return showMessage(tr(STR_UI_PACK_CHANGED));
    const auto code = file->path.substr(start + 1, file->path.size() - start - 6);
    confirmPack(file->path, code.c_str());
  });
}

void LanguageSelectActivity::choosePack() {
  catalog = makeUniqueNoThrow<uilanguagepacks::Catalog>();
  const auto status = catalog ? catalog->discover() : language_cache::Result::Memory;
  if (status != language_cache::Result::Ok || !catalog->count) {
    catalog.reset();
    if (status == language_cache::Result::TooLarge) return offerFileBrowser(tr(STR_UI_PACK_CATALOG_LIMIT));
    if (status != language_cache::Result::Ok) return offerFileBrowser(language_cache::resultName(status));
    return pickPack();
  }
  catalog->labels[catalog->count] = tr(STR_BROWSE_FILES);
  auto menu =
      makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_UI_PACK_FILE,
                                               std::span<const char* const>(catalog->labels, catalog->count + 1), 0);
  if (!menu) {
    catalog.reset();
    return pickPack();
  }
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    auto selected = std::move(catalog);
    const auto* row = std::get_if<MenuResult>(&result.data);
    if (result.isCancelled || !row || row->action < 0) return;
    const size_t index = static_cast<size_t>(row->action);
    if (index == selected->count) return pickPack();
    if (index > selected->count) return;
    const auto& entry = selected->rows[index];
    if (entry.duplicate) return offerFileBrowser(tr(STR_UI_PACK_DUPLICATE));
    confirmPack(std::string(language_cache::DIRECTORY) + "/" + (selected->text + entry.filename),
                selected->text + entry.code);
  });
}

void LanguageSelectActivity::offerFileBrowser(const char* reason) {
  auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_UI_PACK_FILE), reason,
                                                        tr(STR_CANCEL), tr(STR_BROWSE_FILES));
  if (!dialog) return finish();
  startActivityForResult(std::move(dialog), [this](const ActivityResult& answer) {
    if (!answer.isCancelled) pickPack();
  });
}

void LanguageSelectActivity::pickPack() {
  auto picker = makeUniqueNoThrow<FileBrowserActivity>(renderer, mappedInput, language_cache::DIRECTORY,
                                                       FileBrowserActivity::Mode::PickLanguage);
  if (!picker) return finish();
  startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
    const auto* selection = std::get_if<FilePathResult>(&result.data);
    if (result.isCancelled || !selection) return;
    confirmPack(selection->path, nullptr);
  });
}

void LanguageSelectActivity::confirmPack(std::string path, const char* expectedCode) {
  language_cache::Metadata metadata;
  const auto check = uilanguagepacks::inspectFile(path.c_str(), metadata);
  if (check != language_cache::Result::Ok) return showMessage(language_cache::resultName(check));
  if (expectedCode && std::strcmp(expectedCode, metadata.code)) return showMessage(tr(STR_UI_PACK_CHANGED));
  auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_UI_PACK_FILE),
                                                        std::string(metadata.name) + " (" + metadata.code + ")",
                                                        tr(STR_CANCEL), tr(STR_INSTALL));
  if (!dialog) return finish();
  startActivityForResult(std::move(dialog), [this, path = std::move(path),
                                             confirmedCode = std::string(metadata.code)](const ActivityResult& answer) {
    if (answer.isCancelled) return;
    language_cache::Installed installed;
    const auto status = uilanguagepacks::installFile(path.c_str(), confirmedCode.c_str(), installed);
    if (status != language_cache::Result::Ok && status != language_cache::Result::Unchanged)
      return showMessage(language_cache::resultName(status));
    const char* code = installed.metadata.code;
    if (!SETTINGS.saveLanguageChoice(static_cast<uint8_t>(I18n::languageFromCode(code)), code, installed.generation))
      return showMessage(tr(STR_UI_PACK_SAVE_FAILED));
    showMessage(tr(STR_UI_PACK_RESTART));
  });
}

void LanguageSelectActivity::showMessage(const char* message) {
  auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_LANGUAGE), message, "",
                                                        tr(STR_OK_BUTTON), true);
  if (!dialog) return finish();
  startActivityForResult(std::move(dialog), [this](const ActivityResult&) { finish(); });
}

void LanguageSelectActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  // Content: the safe area minus the header band GUI.drawHeader paints.
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // rowItems was built once in onEnter() and is reused here on every repaint.
  fui::ListProps props;
  props.items = rowItems;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  // Label at the value's font size: both sides of the row read as one unit.
  // maxLines=2 also marks the style caller-owned (see textStyleUnset).
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
