#pragma once

#include "activities/UiListActivity.h"
#include "util/Dictionary.h"

class DictionarySuggestionsActivity final : public UiListActivity {
 public:
  DictionarySuggestionsActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("DictionarySuggestions", renderer, input) {}
  static std::unique_ptr<DictionarySuggestionsActivity> prepare(GfxRenderer& renderer, MappedInputManager& input,
                                                                Dictionary& dictionary, const std::string& source,
                                                                const std::string& word,
                                                                Dictionary::LookupResult& result);

 private:
  Dictionary::Suggestions suggestions;
  int listCount() const override { return static_cast<int>(suggestions.count); }
  const char* headerTitle() const override { return tr(STR_DICT_DID_YOU_MEAN); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  static void provideRow(void* context, uint16_t index, freeink::ui::ListItem& row);
};
