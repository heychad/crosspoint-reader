#include "PublisherPageRenderer.h"

#include <Epub/Page.h>
#include <GfxRenderer.h>

#include <algorithm>

#include "fontIds.h"

int publisherPageGutter(const GfxRenderer& renderer) { return std::max(15, renderer.getLineHeight(UI_10_FONT_ID) + 4); }

void drawPublisherPageMarkers(const GfxRenderer& renderer, const Page& page, int contentTop, int contentBottom,
                              int contentLeft) {
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int availableHeight = contentBottom - contentTop;
  if (lineHeight <= 0 || availableHeight < lineHeight) return;
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  const int x = left + 2;
  if (contentLeft - x < lineHeight) return;
  for (uint8_t i = 0; i < page.publisherPageMarkerCount; ++i) {
    const char* label = page.publisherPageMarkers[i].label;
    if (renderer.isFontCacheScanning()) {
      renderer.drawText(UI_10_FONT_ID, x, contentTop, label);
      continue;
    }
    int count = 0;
    int width = 0;
    bool ascii = true;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(label); *p; ++p) {
      if (*p >= 128) ascii = false;
      if (*p <= ' ') continue;
      ++count;
      const char ch[] = {static_cast<char>(*p), '\0'};
      if (*p < 128) width = std::max(width, renderer.getTextWidth(UI_10_FONT_ID, ch));
    }
    if (count == 0) continue;
    const int step = std::max(1, lineHeight - 2);
    const int height = lineHeight + (count - 1) * step;
    if (!ascii || height > availableHeight) {
      const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, label);
      if (textWidth <= 0 || textWidth > availableHeight) continue;
      const int y = std::clamp(contentTop + page.publisherPageMarkers[i].y, contentTop, contentBottom - textWidth);
      renderer.drawTextRotated90CW(UI_10_FONT_ID, x, y + textWidth, label);
      continue;
    }
    if (x + width > contentLeft) continue;
    int y =
        std::clamp(contentTop + page.publisherPageMarkers[i].y - lineHeight / 2, contentTop, contentBottom - height);
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(label); *p; ++p) {
      if (*p <= ' ') continue;
      const char ch[] = {static_cast<char>(*p), '\0'};
      renderer.drawText(UI_10_FONT_ID, x + (width - renderer.getTextWidth(UI_10_FONT_ID, ch)) / 2, y, ch);
      y += step;
    }
  }
}
