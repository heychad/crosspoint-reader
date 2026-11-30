#include <cassert>

#include "DisplayBarTestTarget.h"
#include "personalization/DisplayBar.h"

bool formatDisplayDate(char* text, size_t n) {
  if (halClock.available) std::snprintf(text, n, "30 November 2026");
  return halClock.available;
}
int main() {
  GfxRenderer screen;
  for (int width : {480, 800, 120}) {
    for (unsigned char size : {0, 1, 2}) {
      SETTINGS.displayStatusBarTextSize = size;
      screen.draws.clear();
      screen.clip = {4, 5, width - 8, 100};
      const auto oldClip = screen.clip;
      Rect band{0, 6, width, 78};
      freeink::ui::HeaderProps props;
      props.title = "Library";
      displaybar::drawAndFitHeader(screen, band, props);
      assert(screen.clip == oldClip && screen.draws.front().text == "09:41" && screen.draws.back().text == "82%");
      assert(!props.status.showBattery && !props.status.clockText);
      assert(band.y == 6 + screen.getLineHeight(size) && band.y + band.height == 84);
      assert(props.leadingSize == props.trailingSize && 4 + props.actionOffsetY + props.leadingSize <= band.height);
      int previousEnd = 0;
      for (const auto& draw : screen.draws) {
        assert(draw.font == size && draw.clip[1] >= 6 && draw.clip[1] + draw.clip[3] <= band.y);
        assert(draw.clip[0] >= oldClip[0] && draw.clip[0] + draw.clip[2] <= width - oldClip[0]);
        if (draw.text != "82%") assert(draw.clip[0] >= previousEnd);
        previousEnd = draw.clip[0] + draw.clip[2];
      }
      if (width >= 480) {
        assert(screen.draws.size() == 4 && screen.draws[1].text == "30 November 2026");
        assert(screen.draws[1].x + screen.getTextWidth(size, screen.draws[1].text.c_str()) / 2 == width / 2);
      }
      assert(displaybar::standaloneBandHeight(screen, 20) >= screen.getLineHeight(size) + 6);
    }
  }
  for (unsigned char style : {0, 1, 2}) {
    SETTINGS.displayBarLeft = SETTINGS.displayBarCenter = SETTINGS.displayBarRight = displaybar::Battery;
    SETTINGS.displayBatteryStyle = style;
    screen.draws.clear();
    screen.clip = {0, 0, 480, 800};
    Rect band{0, 6, 480, 30};
    freeink::ui::HeaderProps props;
    displaybar::drawAndFitHeader(screen, band, props);
    int icons = 0, percentages = 0;
    for (const auto& draw : screen.draws) {
      icons += draw.text == "icon";
      percentages += draw.text == "82%";
    }
    assert(icons == (style == 2 ? 0 : 3) && percentages == (style == 1 ? 0 : 3));
  }
  halClock.available = false;
  SETTINGS.displayBarLeft = displaybar::Date;
  SETTINGS.displayBarCenter = displaybar::Clock;
  SETTINGS.displayBarRight = 0;
  screen.draws.clear();
  Rect band{0, 6, 480, 78};
  freeink::ui::HeaderProps props;
  displaybar::drawAndFitHeader(screen, band, props);
  assert(screen.draws.empty() && band.height == 78 && !props.status.showBattery);
  SETTINGS.customDisplayBar = 0;
  assert(displaybar::standaloneBandHeight(screen, 20) == 20);
}
