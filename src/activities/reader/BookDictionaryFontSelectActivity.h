#pragma once

#include "activities/UiListActivity.h"

class BookDictionaryFontSelectActivity final : public UiListActivity {
 public:
  BookDictionaryFontSelectActivity(GfxRenderer& renderer, MappedInputManager& input, bool chooseSize);
  void onEnter() override;

 private:
  bool chooseSize;
  bool pinned = false;
  uint8_t currentSize = 0;
  std::string family;
  std::vector<std::string> labels;
  std::vector<uint8_t> sizes;
  size_t unavailableIndex = SIZE_MAX;

  int listCount() const override { return static_cast<int>(labels.size()); }
  const char* headerTitle() const override {
    return chooseSize ? tr(STR_DICTIONARY_FONT_SIZE) : tr(STR_DICTIONARY_FONT);
  }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  static void provideRow(void* context, uint16_t index, freeink::ui::ListItem& row);
};
