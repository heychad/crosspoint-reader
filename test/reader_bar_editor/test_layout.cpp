#include <cassert>

#include "network/ReaderBarEditor.h"

using namespace readerbareditor;
struct Settings {
  ReaderBar readerTopBar, readerBottomBar;
  uint8_t displayBarLeft = 0, displayBarCenter = 0, displayBarRight = 2;
  uint8_t displayBatteryStyle = 0, displayStatusBarTextSize = 0, customDisplayBar = 0;
  bool readerBarsEnabled = false, legacyXtcTopUsesBottom = true, succeed = true;
  int saves = 0;
  bool saveToFile() {
    ++saves;
    return succeed;
  }
};

int main() {
  Settings settings;
  JsonDocument doc;
  auto refresh = [&]() {
    doc.clear();
    writeLayout(doc["before"].to<JsonObject>(), snapshot(settings));
    doc["after"].set(doc["before"]);
  };
  auto save = [&]() { return apply(settings, doc.as<JsonVariantConst>()); };
  refresh();
  assert(save() == SaveResult::Unchanged && settings.saves == 0);
  doc["after"]["top"]["hidden"] = true;
  doc["after"]["enabled"] = true;
  doc["after"]["bottom"]["slots"][0] = 4;
  doc["after"]["bottom"]["chapterPercentSlots"] = 1;
  assert(save() == SaveResult::Saved && settings.legacyXtcTopUsesBottom);
  assert(settings.readerTopBar.hidden && settings.readerBarsEnabled);
  assert(settings.readerBottomBar.slots[0] == ReaderBarItem::ChapterPercent);
  assert(save() == SaveResult::Stale && settings.saves == 1);

  refresh();
  doc["after"]["top"]["slots"][3] = 3;
  doc["after"]["top"]["stablePageSlots"] = 8;
  settings.succeed = false;
  assert(save() == SaveResult::Failed && settings.legacyXtcTopUsesBottom);
  assert(settings.readerTopBar.slots[3] == ReaderBarItem::Empty);
  settings.succeed = true;
  assert(save() == SaveResult::Saved && !settings.legacyXtcTopUsesBottom);
  assert(settings.readerTopBar.slots[3] == ReaderBarItem::StablePages);

  refresh();
  doc["after"]["top"]["stablePageSlots"] = 1;
  assert(save() == SaveResult::Invalid);
  refresh();
  doc["after"]["top"].remove("hidden");
  assert(save() == SaveResult::Invalid);
  refresh();
  doc["after"]["bottom"]["slots"][0] = 11;
  assert(save() == SaveResult::Invalid);
  refresh();
  doc["after"]["bottom"]["slots"][2] = 9;
  doc["after"]["bottom"]["chapterTimeSlots"] = 4;
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_TIME)
  assert(save() == SaveResult::Saved && settings.readerBottomBar.slots[2] == ReaderBarItem::TimeLeftChapter);
#else
  assert(save() == SaveResult::Invalid);
#endif
  refresh();
  doc["after"]["display"]["slots"][0] = 3;
  doc["after"]["display"]["enabled"] = true;
  doc["after"]["display"]["batteryStyle"] = 2;
  settings.succeed = false;
  assert(save() == SaveResult::Failed && settings.customDisplayBar == 0 && settings.displayBarLeft == 0);
  settings.succeed = true;
  assert(save() == SaveResult::Saved && settings.customDisplayBar == 1 && settings.displayBarLeft == 3);
  assert(save() == SaveResult::Stale);
  refresh();
  doc["after"]["display"]["slots"][1] = 10;
  assert(save() == SaveResult::Invalid && settings.displayBarCenter == 0);
  refresh();
  doc["after"].remove("display");
  assert(save() == SaveResult::Invalid);
  doc["before"].remove("display");
  doc["after"]["enabled"] = false;
  assert(save() == SaveResult::Saved && settings.displayBarLeft == 3 && settings.displayBatteryStyle == 2);
}
