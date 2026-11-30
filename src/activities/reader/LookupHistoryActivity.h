#pragma once

#include "activities/UiListActivity.h"
#include "util/LookupHistory.h"

class LookupHistoryActivity final : public UiListActivity {
 public:
  LookupHistoryActivity(GfxRenderer& renderer, MappedInputManager& input, std::string cache, const std::string& book);
  void onEnter() override;

 private:
  std::string cache;
  std::string olderCache;
  lookuphistory::Recent recent;
  bool readable = false;
  void reload();
  bool handleButtons() override;
  void onRowLongPress(int index) override;
  bool deleteFailed = false;
  int listCount() const override { return readable && recent.count ? static_cast<int>(recent.count) : 1; }
  const char* headerTitle() const override { return tr(STR_LOOKUP_HISTORY); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  static void provideRow(void* context, uint16_t index, freeink::ui::ListItem& row);
};
