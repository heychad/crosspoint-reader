#include "LookupHistoryActivity.h"

#include <Memory.h>
#include <ZipFile.h>

#include <algorithm>

#include "DictionaryWordSelectActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"

LookupHistoryActivity::LookupHistoryActivity(GfxRenderer& renderer, MappedInputManager& input, std::string cache,
                                             const std::string& book)
    : UiListActivity("LookupHistory", renderer, input, true),
      cache(std::move(cache)),
      olderCache("/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(book.data(), book.size()))) {}

void LookupHistoryActivity::onEnter() {
  UiListActivity::onEnter();
  reload();
}

void LookupHistoryActivity::reload() {
  RenderLock lock(*this);
  deleteFailed = false;
  readable = lookuphistory::load(cache, olderCache, recent);
  nav.reset(std::clamp(static_cast<int>(nav.selected), 0, listCount() - 1));
  requestUpdate();
}

void LookupHistoryActivity::provideRow(void* context, uint16_t index, freeink::ui::ListItem& row) {
  const auto& self = *static_cast<LookupHistoryActivity*>(context);
  row = {};
  if (!self.readable)
    row.label = self.deleteFailed ? tr(STR_LOOKUP_HISTORY_DELETE_FAILED) : tr(STR_LOOKUP_HISTORY_READ_FAILED);
  else if (!self.recent.count)
    row.label = tr(STR_LOOKUP_HISTORY_EMPTY);
  else if (index < self.recent.count) {
    const auto& entry = self.recent.rows[index];
    row.label = entry.label;
    switch (entry.status) {
      case lookuphistory::Status::Direct:
        row.value = "√";
        break;
      case lookuphistory::Status::Stem:
      case lookuphistory::Status::AltForm:
        row.value = "~";
        break;
      case lookuphistory::Status::Suggestion:
        row.value = "?";
        break;
      case lookuphistory::Status::NotFound:
        row.value = "×";
        break;
    }
  }
  row.actionValue = index;
}

void LookupHistoryActivity::activateIndex(int index) {
  if (!readable) {
    reload();
    return;
  }
  if (index < 0 || static_cast<size_t>(index) >= recent.count) return;
  const auto& row = recent.rows[index];
  std::string word, source;
  if (lookuphistory::readEntry(row.legacy ? olderCache : cache, row, word, source)) {
    auto lookup = makeUniqueNoThrow<DictionaryWordSelectActivity>(renderer, mappedInput, nullptr, 0, 0, std::move(word),
                                                                  cache, std::move(source));
    if (lookup) {
      app.clearTapFlash();
      startActivityForResult(std::move(lookup), [this](const ActivityResult&) { reload(); });
      return;
    }
    LOG_ERR("LH", "Cannot allocate lookup activity");
  }
  RenderLock lock(*this);
  readable = false;
  nav.reset(0);
  requestUpdate();
}

bool LookupHistoryActivity::handleButtons() {
  constexpr unsigned long DELETE_HOLD_MS = 600;
  if (readable && recent.count && mappedInput.wasReleased(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() >= DELETE_HOLD_MS) {
    onRowLongPress(nav.selected);
    return true;
  }
  return UiListActivity::handleButtons();
}

void LookupHistoryActivity::onRowLongPress(int index) {
  if (!readable || index < 0 || static_cast<size_t>(index) >= recent.count) return;
  const auto& row = recent.rows[index];
  auto prompt = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_LOOKUP_HISTORY_DELETE), row.label,
                                                        tr(STR_CANCEL), tr(STR_DELETE));
  if (!prompt) {
    LOG_ERR("LH", "Cannot allocate delete confirmation");
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(prompt), [this, index](const ActivityResult& result) {
    if (result.isCancelled) return;
    const auto& selected = recent.rows[index];
    if (lookuphistory::removeEntry(selected.legacy ? olderCache : cache, selected)) {
      reload();
      return;
    }
    RenderLock lock(*this);
    readable = false;
    deleteFailed = true;
    nav.reset(0);
    requestUpdate();
  });
}

void LookupHistoryActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(freeink::ui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight),
                                                        0, static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  freeink::ui::ListProps props;
  props.rowProvider = &LookupHistoryActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = freeink::ui::InputTouch | freeink::ui::InputLongPress;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
