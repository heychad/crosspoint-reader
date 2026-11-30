#pragma once

#include <cstdint>

class GfxRenderer;
namespace freeink::ui {
struct HeaderProps;
struct Rect;
}  // namespace freeink::ui

namespace displaybar {
enum Item : uint8_t { Empty, Clock, Battery, Date };
enum BatteryStyle : uint8_t { IconAndPercent, IconOnly, PercentOnly };

int standaloneBandHeight(const GfxRenderer& renderer, int themeHeight);

// Draw the personal status strip and fit the existing title and touch controls below it.
void drawAndFitHeader(const GfxRenderer& renderer, freeink::ui::Rect& band, freeink::ui::HeaderProps& props);
}  // namespace displaybar
