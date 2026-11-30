#pragma once

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace freeink::ui {
struct Rect {
  int x, y, width, height;
  int right() const { return x + width; }
};
struct HeaderProps {
  struct {
    bool showBattery = true;
    const char* clockText = "old";
    int stripHeight = 20, edgeInset = 12;
    struct {
      unsigned char percent = 82;
      int gap = 4;
    } battery;
  } status;
  const char* title = nullptr;
  int titleOffsetY = 0, actionOffsetY = 0, leadingSize = 48, trailingSize = 48;
};
}  // namespace freeink::ui
using Rect = freeink::ui::Rect;
namespace BoardConfig {
struct BoardProfile {
  int headerOffsetY = 6;
};
inline BoardProfile ACTIVE;
}  // namespace BoardConfig
struct TestSettings {
  unsigned char customDisplayBar = 1, displayStatusBarTextSize = 0;
  unsigned char displayBarLeft = 1, displayBarCenter = 3, displayBarRight = 2, displayBatteryStyle = 0;
  unsigned char clockFormat = 0;
};
inline TestSettings SETTINGS;
struct TestClock {
  bool available = true;
  bool formatTime(char* out, size_t n, bool) const {
    if (available) std::snprintf(out, n, "09:41");
    return available;
  }
};
inline TestClock halClock;
constexpr int SMALL_FONT_ID = 0, UI_10_FONT_ID = 1, UI_12_FONT_ID = 2;
struct ScaleSpec {
  int titleFontId = 3;
};
inline ScaleSpec uiScaleSpec() { return {}; }

struct Draw {
  int font, x, y;
  std::string text;
  std::array<int, 4> clip;
};
class GfxRenderer {
 public:
  mutable std::vector<Draw> draws;
  mutable std::array<int, 4> clip{0, 0, 480, 800};
  int getLineHeight(int font) const { return 16 + 4 * font; }
  int getTextWidth(int font, const char* text) const { return (8 + font) * static_cast<int>(strlen(text)); }
  auto getClipRect() const { return clip; }
  void setClipRect(int x, int y, int w, int h) const { clip = {x, y, w, h}; }
  void drawText(int font, int x, int y, const char* text) const { draws.push_back({font, x, y, text, clip}); }
  void fillRect(int, int, int, int, bool) const {}
};
class UITheme {
 public:
  static UITheme& getInstance() {
    static UITheme value;
    return value;
  }
  struct Metrics {
    int batteryWidth = 15, batteryHeight = 12;
  };
  Metrics getMetrics() const { return {}; }
  void drawBatteryLeft(const GfxRenderer& r, Rect rect, bool, int font) const {
    r.drawText(font, rect.x, rect.y, "icon");
  }
};
#define GUI UITheme::getInstance()
