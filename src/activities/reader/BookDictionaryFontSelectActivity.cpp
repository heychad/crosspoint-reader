#include "BookDictionaryFontSelectActivity.h"

#include <algorithm>

#include "CrossPointSettings.h"
#include "ReaderFontSizes.h"
#include "SdCardFontSystem.h"
#include "components/UITheme.h"
#include "personalization/CrossInkFontName.h"

BookDictionaryFontSelectActivity::BookDictionaryFontSelectActivity(GfxRenderer& renderer, MappedInputManager& input,
                                                                   bool chooseSize)
    : UiListActivity("BookDictionaryFont", renderer, input), chooseSize(chooseSize) {}

void BookDictionaryFontSelectActivity::onEnter() {
  RenderLock lock(*this);
  UiListActivity::onEnter();
  sdFontSystem.refreshIfDirty();
  const auto& registry = sdFontSystem.registry();
  pinned = SETTINGS.bookDictionaryFontDefaults() != nullptr;
  family = SETTINGS.dictionarySdFontFamilyName;
  currentSize = SETTINGS.dictionaryFontPointSize;
  labels.emplace_back(chooseSize && pinned ? tr(STR_USE_READER_FONT_SIZE) : tr(STR_USE_GLOBAL_SETTING));
  int selected = 0;
  if (chooseSize) {
    if (family.empty()) family = SETTINGS.sdFontFamilyName;
    if (!family.empty() && registry.findFamily(family.c_str())) {
      sizes = readerFontPointSizes(&registry, family.c_str());
      for (uint8_t size : sizes) {
        labels.push_back(std::to_string(size) + " pt");
        if (pinned && size == currentSize) selected = listCount() - 1;
      }
    }
  } else {
    for (const auto& installed : registry.getFamilies()) {
      if (labels.size() >= static_cast<size_t>(INT16_MAX)) break;
      if (!crossink::compatibleFontName(installed.name.c_str(), installed.name.size(),
                                        sizeof(SETTINGS.dictionarySdFontFamilyName)))
        continue;
      labels.push_back(installed.name);
      if (pinned && family == installed.name) selected = listCount() - 1;
    }
    if (pinned && !selected && !family.empty()) {
      unavailableIndex = labels.size();
      labels.push_back(family + " (" + tr(STR_DICT_FONT_UNAVAILABLE) + ")");
      selected = listCount() - 1;
    }
  }
  nav.reset(selected);
}

void BookDictionaryFontSelectActivity::provideRow(void* context, uint16_t index, freeink::ui::ListItem& row) {
  const auto& self = *static_cast<BookDictionaryFontSelectActivity*>(context);
  row = {};
  if (index >= self.labels.size()) return;
  row.label = self.labels[index].c_str();
  row.actionValue = index;
}

void BookDictionaryFontSelectActivity::activateIndex(int index) {
  if (index < 0 || index >= listCount() || static_cast<size_t>(index) == unavailableIndex) return;
  if (chooseSize) {
    setResult(
        BookDictionaryFontResult{!index && !pinned ? std::string{} : family, index ? sizes[index - 1] : uint8_t{0}});
  } else {
    setResult(BookDictionaryFontResult{index ? labels[index] : std::string{}, index ? currentSize : uint8_t{0}});
  }
  finish();
}

void BookDictionaryFontSelectActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(freeink::ui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight),
                                                        0, static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  freeink::ui::ListProps props;
  props.rowProvider = &BookDictionaryFontSelectActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = freeink::ui::InputTouch;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
