#include "DictionarySuggestionsActivity.h"

#include <Memory.h>

#include "components/UITheme.h"

std::unique_ptr<DictionarySuggestionsActivity> DictionarySuggestionsActivity::prepare(
    GfxRenderer& renderer, MappedInputManager& input, Dictionary& dictionary, const std::string& source,
    const std::string& word, Dictionary::LookupResult& result) {
  auto list = makeUniqueNoThrow<DictionarySuggestionsActivity>(renderer, input);
  if (!list) {
    result = Dictionary::LookupResult::LowMemory;
    return {};
  }
  result = dictionary.findSimilar(source, word, list->suggestions);
  if (result != Dictionary::LookupResult::Found) return {};
  return list;
}

void DictionarySuggestionsActivity::provideRow(void* context, uint16_t index, freeink::ui::ListItem& row) {
  const auto& self = *static_cast<DictionarySuggestionsActivity*>(context);
  row = {};
  if (index >= self.suggestions.count) return;
  row.label = self.suggestions.items[index].word;
  row.actionValue = index;
}

void DictionarySuggestionsActivity::activateIndex(int index) {
  if (index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  setResult(WordResult{suggestions.items[index].word});
  finish();
}

void DictionarySuggestionsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(freeink::ui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight),
                                                        0, static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  freeink::ui::ListProps props;
  props.rowProvider = &DictionarySuggestionsActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = freeink::ui::InputTouch;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
