#pragma once

#include "personalization/ReaderBarsJson.h"

namespace readerbareditor {
struct DisplayLayout {
  std::array<uint8_t, 3> slots;
  uint8_t batteryStyle, textSize;
  bool enabled;
};

struct Layout {
  ReaderBar top, bottom;
  bool enabled;
  DisplayLayout display;
};

template <typename Settings>
Layout snapshot(const Settings& settings) {
  return {settings.readerTopBar,
          settings.readerBottomBar,
          settings.readerBarsEnabled,
          {{settings.displayBarLeft, settings.displayBarCenter, settings.displayBarRight},
           settings.displayBatteryStyle,
           settings.displayStatusBarTextSize,
           settings.customDisplayBar != 0}};
}

inline void writeLayout(JsonObject out, const Layout& layout, bool includeDisplay = true) {
  writeReaderBar(out["top"].to<JsonObject>(), layout.top);
  writeReaderBar(out["bottom"].to<JsonObject>(), layout.bottom);
  out["enabled"] = layout.enabled;
  if (includeDisplay) {
    auto display = out["display"].to<JsonObject>();
    auto slots = display["slots"].to<JsonArray>();
    for (auto item : layout.display.slots) slots.add(item);
    display["batteryStyle"] = layout.display.batteryStyle;
    display["textSize"] = layout.display.textSize;
    display["enabled"] = layout.display.enabled;
  }
}

inline bool readDisplay(JsonVariantConst source, DisplayLayout& layout) {
  const auto slots = source["slots"].as<JsonArrayConst>();
  if (slots.size() != layout.slots.size() || !source["enabled"].is<bool>()) return false;
  for (unsigned i = 0; i < slots.size(); ++i) {
    if (!slots[i].is<uint8_t>() || slots[i].as<uint8_t>() > 3) return false;
    layout.slots[i] = slots[i].as<uint8_t>();
  }
  for (const auto* key : {"batteryStyle", "textSize"})
    if (!source[key].is<uint8_t>() || source[key].as<uint8_t>() > 2) return false;
  layout.batteryStyle = source["batteryStyle"].as<uint8_t>();
  layout.textSize = source["textSize"].as<uint8_t>();
  layout.enabled = source["enabled"].as<bool>();
  return true;
}

template <typename Settings>
void setLayout(Settings& settings, const Layout& layout) {
  settings.readerTopBar = layout.top;
  settings.readerBottomBar = layout.bottom;
  settings.readerBarsEnabled = layout.enabled;
  settings.displayBarLeft = layout.display.slots[0];
  settings.displayBarCenter = layout.display.slots[1];
  settings.displayBarRight = layout.display.slots[2];
  settings.displayBatteryStyle = layout.display.batteryStyle;
  settings.displayStatusBarTextSize = layout.display.textSize;
  settings.customDisplayBar = layout.display.enabled;
}

enum class SaveResult { Invalid, Busy, Stale, Unchanged, Saved, Failed };

template <typename Settings>
SaveResult apply(Settings& settings, JsonVariantConst request) {
  const auto previous = snapshot(settings);
  JsonDocument canonical;
  const bool includeDisplay = !request["before"]["display"].isUnbound();
  if (includeDisplay == request["after"]["display"].isUnbound()) return SaveResult::Invalid;
  writeLayout(canonical.to<JsonObject>(), previous, includeDisplay);
  if (canonical.overflowed()) return SaveResult::Busy;
  if (!request["before"].is<JsonObjectConst>() || !request["after"].is<JsonObjectConst>()) return SaveResult::Invalid;
  if (request["before"] != canonical.as<JsonVariantConst>()) return SaveResult::Stale;

  const auto after = request["after"];
  Layout next = previous;
  if (includeDisplay && !readDisplay(after["display"], next.display)) return SaveResult::Invalid;
  if (!after["enabled"].is<bool>() || !readReaderBar(after["top"], next.top) ||
      !readReaderBar(after["bottom"], next.bottom))
    return SaveResult::Invalid;
  next.enabled = after["enabled"].as<bool>();
  if (after == canonical.as<JsonVariantConst>()) return SaveResult::Unchanged;

  // The disk reader tolerates old and malformed optional fields. Web edits must round-trip exactly.
  writeLayout(canonical.to<JsonObject>(), next, includeDisplay);
  if (canonical.overflowed()) return SaveResult::Busy;
  if (after != canonical.as<JsonVariantConst>()) return SaveResult::Invalid;

  const bool legacy = settings.legacyXtcTopUsesBottom;
  ReaderBar oldTop = previous.top;
  oldTop.hidden = next.top.hidden;  // Visibility alone preserves the imported XTC top layout.
  if (!(oldTop == next.top)) settings.legacyXtcTopUsesBottom = false;
  setLayout(settings, next);
  if (settings.saveToFile()) return SaveResult::Saved;
  setLayout(settings, previous);
  settings.legacyXtcTopUsesBottom = legacy;
  return SaveResult::Failed;
}
}  // namespace readerbareditor
