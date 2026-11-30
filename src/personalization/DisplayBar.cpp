#include "DisplayBar.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <components/controls/header.h>

#include <algorithm>
#include <array>
#include <cstdio>

#include "CrossPointSettings.h"
#include "DisplayDate.h"
#include "ReaderBars.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace displaybar {
namespace {
int displayFont() {
  constexpr int fonts[] = {SMALL_FONT_ID, UI_10_FONT_ID, UI_12_FONT_ID};
  return fonts[std::min<unsigned>(SETTINGS.displayStatusBarTextSize, 2)];
}
}  // namespace

int standaloneBandHeight(const GfxRenderer& renderer, int themeHeight) {
  if (!SETTINGS.customDisplayBar) return themeHeight;
  return std::max(themeHeight, renderer.getLineHeight(displayFont()) + BoardConfig::ACTIVE.headerOffsetY);
}

void drawAndFitHeader(const GfxRenderer& renderer, freeink::ui::Rect& band, freeink::ui::HeaderProps& props) {
  const auto& settings = SETTINGS;
  const std::array items{settings.displayBarLeft, settings.displayBarCenter, settings.displayBarRight};
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int font = displayFont();
  const int lineHeight = renderer.getLineHeight(font);
  const int inset = props.status.edgeInset;
  const int left = band.x + inset, right = band.right() - inset;
  const bool showIcon = settings.displayBatteryStyle != PercentOnly;
  const bool showPercentage = settings.displayBatteryStyle != IconOnly;
  char clock[10]{}, date[32]{}, percent[8]{};
  if (std::find(items.begin(), items.end(), Clock) != items.end())
    halClock.formatTime(clock, sizeof(clock), settings.clockFormat == 1);
  if (std::find(items.begin(), items.end(), Date) != items.end()) formatDisplayDate(date, sizeof(date));
  if (showPercentage) snprintf(percent, sizeof(percent), "%u%%", static_cast<unsigned>(props.status.battery.percent));

  constexpr unsigned slots[] = {0, ReaderBar::CENTER, 6};
  std::array<const char*, 3> texts{};
  std::array<int, ReaderBar::SLOT_COUNT> widths{};
  const int batteryWidth = showIcon ? metrics.batteryWidth + (showPercentage ? props.status.battery.gap : 0) : 0;
  for (unsigned i = 0; i < items.size(); ++i) {
    switch (items[i]) {
      case Clock:
        texts[i] = clock;
        break;
      case Date:
        texts[i] = date;
        break;
      case Battery:
        texts[i] = percent;
        break;
      default:
        texts[i] = "";
        break;
    }
    widths[slots[i]] = renderer.getTextWidth(font, texts[i]) + (items[i] == Battery ? batteryWidth : 0);
  }
  props.status.showBattery = false;
  props.status.clockText = nullptr;
  props.status.stripHeight = 0;
  props.titleOffsetY = 0;
  const bool visible = std::any_of(widths.begin(), widths.end(), [](int w) { return w > 0; });
  // Keep a title row in the short Home band. Clip oversized status text to its own strip.
  const int titleRoom = props.title && *props.title ? renderer.getLineHeight(uiScaleSpec().titleFontId) : 0;
  const int strip = visible ? std::clamp(std::max(lineHeight, metrics.batteryHeight), 0,
                                         std::max(0, static_cast<int>(band.height) - titleRoom))
                            : 0;
  if (strip) renderer.fillRect(band.x, band.y, band.width, strip, false);
  if (strip && right > left) {
    const auto bounds = layoutReaderBar(widths, left, right, 0, 4);
    const auto clip = renderer.getClipRect();
    const int y = band.y + (strip - lineHeight) / 2;
    for (unsigned i = 0; i < items.size(); ++i) {
      const auto slot = slots[i];
      int width = widths[slot], x = bounds.x[slot];
      if (slot == ReaderBar::CENTER) {
        width = std::min(width, bounds.centerRight - bounds.centerLeft);
        x = std::clamp(left + (right - left - width) / 2, bounds.centerLeft, bounds.centerRight - width);
      }
      const int x0 = std::max(x, clip[0]), y0 = std::max<int>(band.y, clip[1]);
      const int x1 = std::min(x + width, clip[0] + clip[2]), y1 = std::min(band.y + strip, clip[1] + clip[3]);
      if (x1 <= x0 || y1 <= y0) continue;
      renderer.setClipRect(x0, y0, x1 - x0, y1 - y0);
      if (items[i] == Battery && showIcon) {
        GUI.drawBatteryLeft(renderer, Rect{x, y, metrics.batteryWidth, metrics.batteryHeight}, false, font);
        x += batteryWidth;
      }
      if (*texts[i]) renderer.drawText(font, x, y, texts[i]);
    }
    renderer.setClipRect(clip[0], clip[1], clip[2], clip[3]);
  }
  band.y += strip;
  band.height -= strip;
  const int button = std::clamp(static_cast<int>(band.height) - 8, 1, 48);
  props.leadingSize = props.trailingSize = button;
  props.actionOffsetY = std::max(0, (band.height - button) / 2 - 4);
}
}  // namespace displaybar
