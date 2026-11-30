#pragma once

#include "personalization/ReaderBarsJson.h"

namespace readerbareditor {
struct Layout {
  ReaderBar top, bottom;
  bool enabled;
};

template <typename Settings>
Layout snapshot(const Settings& settings) {
  return {settings.readerTopBar, settings.readerBottomBar, settings.readerBarsEnabled};
}

inline void writeLayout(JsonObject out, const Layout& layout) {
  writeReaderBar(out["top"].to<JsonObject>(), layout.top);
  writeReaderBar(out["bottom"].to<JsonObject>(), layout.bottom);
  out["enabled"] = layout.enabled;
}

enum class SaveResult { Invalid, Busy, Stale, Unchanged, Saved, Failed };

template <typename Settings>
SaveResult apply(Settings& settings, JsonVariantConst request) {
  const auto previous = snapshot(settings);
  JsonDocument canonical;
  writeLayout(canonical.to<JsonObject>(), previous);
  if (canonical.overflowed()) return SaveResult::Busy;
  if (!request["before"].is<JsonObjectConst>() || !request["after"].is<JsonObjectConst>()) return SaveResult::Invalid;
  if (request["before"] != canonical.as<JsonVariantConst>()) return SaveResult::Stale;

  const auto after = request["after"];
  Layout next{};
  if (!after["enabled"].is<bool>() || !readReaderBar(after["top"], next.top) ||
      !readReaderBar(after["bottom"], next.bottom))
    return SaveResult::Invalid;
  next.enabled = after["enabled"].as<bool>();
  if (after == canonical.as<JsonVariantConst>()) return SaveResult::Unchanged;

  // The disk reader tolerates old and malformed optional fields. Web edits must round-trip exactly.
  writeLayout(canonical.to<JsonObject>(), next);
  if (canonical.overflowed()) return SaveResult::Busy;
  if (after != canonical.as<JsonVariantConst>()) return SaveResult::Invalid;

  const bool legacy = settings.legacyXtcTopUsesBottom;
  ReaderBar oldTop = previous.top;
  oldTop.hidden = next.top.hidden;  // Visibility alone preserves the imported XTC top layout.
  if (!(oldTop == next.top)) settings.legacyXtcTopUsesBottom = false;
  settings.readerTopBar = next.top;
  settings.readerBottomBar = next.bottom;
  settings.readerBarsEnabled = next.enabled;
  if (settings.saveToFile()) return SaveResult::Saved;
  settings.readerTopBar = previous.top;
  settings.readerBottomBar = previous.bottom;
  settings.readerBarsEnabled = previous.enabled;
  settings.legacyXtcTopUsesBottom = legacy;
  return SaveResult::Failed;
}
}  // namespace readerbareditor
