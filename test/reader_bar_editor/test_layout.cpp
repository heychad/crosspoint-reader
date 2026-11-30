#include <cassert>

#include "network/ReaderBarEditor.h"

using namespace readerbareditor;
struct Settings {
  ReaderBar readerTopBar, readerBottomBar;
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
}
