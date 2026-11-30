#include "Page.h"

#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>
#include <Serialization.h>
#include <Utf8.h>

namespace {
// Both cache tags decode to a regular PageLine so reader navigation sees one text element type.
constexpr uint8_t RULED_LINE_TAG = 6;
static_assert(RULED_LINE_TAG > TAG_PageBorderBox);

template <typename Predicate>
void renderFilteredPageElements(const std::vector<std::unique_ptr<PageElement>>& elements, GfxRenderer& renderer,
                                const int fontId, const int xOffset, const int yOffset, Predicate&& predicate) {
  for (const auto& element : elements) {
    if (predicate(*element)) {
      element->render(renderer, fontId, xOffset, yOffset);
    }
  }
}

bool isBorderBox(const PageElement& element) { return element.getTag() == TAG_PageBorderBox; }

void renderBoxBackgrounds(const std::vector<std::unique_ptr<PageElement>>& elements, GfxRenderer& renderer,
                          const int xOffset, const int yOffset) {
  for (const auto& element : elements) {
    if (isBorderBox(*element)) {
      static_cast<const PageBorderBox&>(*element).renderBackground(renderer, xOffset, yOffset);
    }
  }
}

// Draws one border edge as a strip along a box side.
void drawBorderEdge(const GfxRenderer& renderer, const int x, const int y, const int length, const CssBorderSide& side,
                    const bool horizontal) {
  const int thickness = side.width;
  const auto strip = [&](const int offset, const int along, const int span, const int depth) {
    if (horizontal) {
      renderer.fillRect(x + along, y + offset, span, depth, true);
    } else {
      renderer.fillRect(x + offset, y + along, depth, span, true);
    }
  };
  switch (side.style) {
    case CssBorderStyle::Double:
      if (thickness >= 3) {
        const int line = std::max(1, thickness / 3);
        strip(0, 0, length, line);
        strip(thickness - line, 0, length, line);
        return;
      }
      break;
    case CssBorderStyle::Dotted:
    case CssBorderStyle::Dashed: {
      const int dash = side.style == CssBorderStyle::Dotted ? thickness : std::max(3, thickness * 3);
      const int gap = side.style == CssBorderStyle::Dotted ? std::max(2, thickness) : std::max(2, thickness * 2);
      for (int along = 0; along < length; along += dash + gap)
        strip(0, along, std::min(dash, length - along), thickness);
      return;
    }
    default:
      break;
  }
  strip(0, 0, length, thickness);
}

}  // namespace

void PageLine::render(GfxRenderer& renderer, const int fontId, const int xOffset, const int yOffset) {
  block->render(renderer, fontId, xPos + xOffset, yPos + yOffset);
}

bool PageLine::serialize(HalFile& file) {
  if (!serialization::tryWritePod(file, xPos)) return false;
  if (!serialization::tryWritePod(file, yPos)) return false;

  if (hasRuledRow() &&
      (!serialization::tryWritePod(file, ruledHeight) || !serialization::tryWritePod(file, textOffset)))
    return false;

  // serialize TextBlock pointed to by PageLine
  return block->serialize(file);
}

std::unique_ptr<PageLine> PageLine::deserialize(HalFile& file, bool ruled) {
  int16_t xPos;
  int16_t yPos;
  if (!serialization::tryReadPod(file, xPos) || !serialization::tryReadPod(file, yPos)) return nullptr;

  int16_t height = 0, offset = 0;
  if (ruled && (!serialization::tryReadPod(file, height) || height <= 0 || !serialization::tryReadPod(file, offset)))
    return nullptr;
  auto tb = TextBlock::deserialize(file);
  if (!tb) {
    LOG_ERR("PGE", "Deserialization failed: null TextBlock");
    return nullptr;
  }

  auto line = makeUniqueNoThrow<PageLine>(std::move(tb), xPos, yPos);
  if (!line) {
    LOG_ERR("PGE", "Deserialization failed: could not allocate PageLine");
    return nullptr;
  }
  line->setRuledRow(height, offset);
  return line;
}

void PageImage::render(GfxRenderer& renderer, const int fontId, const int xOffset, const int yOffset) {
  // Images don't use fontId or text rendering
  imageBlock->render(renderer, xPos + xOffset, yPos + yOffset);
}

void PageImage::renderPlaceholder(GfxRenderer& renderer, const int xOffset, const int yOffset) const {
  imageBlock->renderPlaceholder(renderer, xPos + xOffset, yPos + yOffset);
}

bool PageImage::serialize(HalFile& file) {
  if (!serialization::tryWritePod(file, xPos)) return false;
  if (!serialization::tryWritePod(file, yPos)) return false;

  // serialize ImageBlock
  return imageBlock->serialize(file);
}

std::unique_ptr<PageImage> PageImage::deserialize(HalFile& file) {
  int16_t xPos;
  int16_t yPos;
  if (!serialization::tryReadPod(file, xPos) || !serialization::tryReadPod(file, yPos)) return nullptr;

  auto ib = ImageBlock::deserialize(file);
  if (!ib) {
    LOG_ERR("PGE", "Deserialization failed: null ImageBlock");
    return nullptr;
  }
  auto image = makeUniqueNoThrow<PageImage>(std::move(ib), xPos, yPos);
  if (!image) {
    LOG_ERR("PGE", "Deserialization failed: could not allocate PageImage");
    return nullptr;
  }
  return image;
}

void PageHorizontalRule::render(GfxRenderer& renderer, const int fontId, const int xOffset, const int yOffset) {
  (void)fontId;
  if (width == 0 || thickness == 0) {
    return;
  }

  renderer.drawLine(xPos + xOffset, yPos + yOffset, xPos + xOffset + width - 1, yPos + yOffset, thickness, true);
}

bool PageHorizontalRule::serialize(HalFile& file) {
  if (!serialization::tryWritePod(file, xPos)) return false;
  if (!serialization::tryWritePod(file, yPos)) return false;
  if (!serialization::tryWritePod(file, width)) return false;
  if (!serialization::tryWritePod(file, thickness)) return false;
  return true;
}

std::unique_ptr<PageHorizontalRule> PageHorizontalRule::deserialize(HalFile& file) {
  int16_t xPos = 0;
  int16_t yPos = 0;
  uint16_t width = 0;
  uint8_t thickness = 0;
  if (!serialization::tryReadPod(file, xPos) || !serialization::tryReadPod(file, yPos) ||
      !serialization::tryReadPod(file, width) || !serialization::tryReadPod(file, thickness))
    return nullptr;

  if (width == 0 || thickness == 0) {
    LOG_ERR("PGE", "Deserialization failed: invalid horizontal rule metadata (width=%u thickness=%u)", width,
            thickness);
    return nullptr;
  }

  auto rule = makeUniqueNoThrow<PageHorizontalRule>(width, thickness, xPos, yPos);
  if (!rule) {
    LOG_ERR("PGE", "Deserialization failed: could not allocate PageHorizontalRule");
    return nullptr;
  }
  return rule;
}

PageDropCap::PageDropCap(const int32_t fontId, const uint16_t scale256, const EpdFontFamily::Style style,
                         const char* utf8, const int16_t xPos, const int16_t yPos)
    : PageElement(xPos, yPos), fontId(fontId), scale256(scale256), style(style) {
  strncpy(text, utf8, MAX_TEXT_BYTES);
}

void PageDropCap::render(GfxRenderer& renderer, const int sectionFontId, const int xOffset, const int yOffset) {
  // A sized variant that can no longer be loaded draws from the section font instead.
  const int drawFontId = renderer.ensureFontLoaded(fontId) ? fontId : sectionFontId;
  int x = xPos + xOffset;
  const auto* cursor = reinterpret_cast<const unsigned char*>(text);
  while (const uint32_t cp = utf8NextCodepoint(&cursor)) {
    x += renderer.drawScaledCodepoint(drawFontId, cp, style, x, yPos + yOffset, scale256);
  }
}

bool PageDropCap::serialize(HalFile& file) {
  if (!serialization::tryWritePod(file, xPos)) return false;
  if (!serialization::tryWritePod(file, yPos)) return false;
  if (!serialization::tryWritePod(file, fontId)) return false;
  if (!serialization::tryWritePod(file, scale256)) return false;
  if (!serialization::tryWritePod(file, static_cast<uint8_t>(style))) return false;
  const auto length = static_cast<uint8_t>(strnlen(text, MAX_TEXT_BYTES));
  if (!serialization::tryWritePod(file, length)) return false;
  return file.write(text, length) == length;
}

std::unique_ptr<PageDropCap> PageDropCap::deserialize(HalFile& file) {
  int16_t xPos = 0;
  int16_t yPos = 0;
  int32_t fontId = 0;
  uint16_t scale256 = 0;
  uint8_t style = 0;
  uint8_t length = 0;
  if (!serialization::tryReadPod(file, xPos) || !serialization::tryReadPod(file, yPos) ||
      !serialization::tryReadPod(file, fontId) || !serialization::tryReadPod(file, scale256) ||
      !serialization::tryReadPod(file, style) || !serialization::tryReadPod(file, length))
    return nullptr;
  char text[MAX_TEXT_BYTES + 1] = {};
  if (length == 0 || length > MAX_TEXT_BYTES || scale256 == 0 || file.read(text, length) != length) {
    LOG_ERR("PGE", "Deserialization failed: invalid drop cap");
    return nullptr;
  }
  auto dropCap =
      makeUniqueNoThrow<PageDropCap>(fontId, scale256, static_cast<EpdFontFamily::Style>(style), text, xPos, yPos);
  if (!dropCap) LOG_ERR("PGE", "Deserialization failed: could not allocate PageDropCap");
  return dropCap;
}

void PageBorderBox::renderBackground(GfxRenderer& renderer, const int xOffset, const int yOffset) const {
  if (shaded) renderer.fillRectDither(xPos + xOffset, yPos + yOffset, width, height, Color::LightGray);
}

void PageBorderBox::render(GfxRenderer& renderer, const int, const int xOffset, const int yOffset) {
  const int x = xPos + xOffset;
  const int y = yPos + yOffset;
  const CssBorderSide& top = sides[0];
  const CssBorderSide& right = sides[1];
  const CssBorderSide& bottom = sides[2];
  const CssBorderSide& left = sides[3];
  if (top.visible()) drawBorderEdge(renderer, x, y, width, top, true);
  if (bottom.visible()) drawBorderEdge(renderer, x, y + height - bottom.width, width, bottom, true);
  if (left.visible()) drawBorderEdge(renderer, x, y, height, left, false);
  if (right.visible()) drawBorderEdge(renderer, x + width - right.width, y, height, right, false);
}

bool PageBorderBox::serialize(HalFile& file) {
  if (!serialization::tryWritePod(file, xPos)) return false;
  if (!serialization::tryWritePod(file, yPos)) return false;
  if (!serialization::tryWritePod(file, width)) return false;
  if (!serialization::tryWritePod(file, height)) return false;
  for (const CssBorderSide& side : sides) {
    if (!serialization::tryWritePod(file, side.width)) return false;
    if (!serialization::tryWritePod(file, static_cast<uint8_t>(side.style))) return false;
  }
  if (!serialization::tryWritePod(file, shaded)) return false;
  return true;
}

std::unique_ptr<PageBorderBox> PageBorderBox::deserialize(HalFile& file) {
  int16_t xPos = 0;
  int16_t yPos = 0;
  uint16_t width = 0;
  uint16_t height = 0;
  CssBorderSide sides[4];
  bool shaded = false;
  if (!serialization::tryReadPod(file, xPos) || !serialization::tryReadPod(file, yPos) ||
      !serialization::tryReadPod(file, width) || !serialization::tryReadPod(file, height))
    return nullptr;
  for (CssBorderSide& side : sides) {
    uint8_t style = 0;
    if (!serialization::tryReadPod(file, side.width) || !serialization::tryReadPod(file, style)) return nullptr;
    if (style > static_cast<uint8_t>(CssBorderStyle::Dashed)) {
      LOG_ERR("PGE", "Deserialization failed: invalid border style %u", style);
      return nullptr;
    }
    side.style = static_cast<CssBorderStyle>(style);
  }
  if (!serialization::tryReadPod(file, shaded)) return nullptr;
  if (width == 0 || height == 0) {
    LOG_ERR("PGE", "Deserialization failed: empty border box");
    return nullptr;
  }
  auto box = makeUniqueNoThrow<PageBorderBox>(width, height, sides, shaded, xPos, yPos);
  if (!box) LOG_ERR("PGE", "Deserialization failed: could not allocate PageBorderBox");
  return box;
}

// Backgrounds precede every border, including borders inside shaded containers.
void Page::render(GfxRenderer& renderer, const int fontId, const int xOffset, const int yOffset) const {
  renderBoxBackgrounds(elements, renderer, xOffset, yOffset);
  renderFilteredPageElements(elements, renderer, fontId, xOffset, yOffset, isBorderBox);
  renderFilteredPageElements(elements, renderer, fontId, xOffset, yOffset,
                             [](const PageElement& element) { return !isBorderBox(element); });
}

void Page::renderWithRuling(GfxRenderer& renderer, int fontId, int left, int top, int right, int bottom,
                            float lineCompression, uint8_t shade, bool placeholders) const {
  if (!shade || shade > 3 || renderer.isFontCacheScanning() || renderer.getRenderMode() != GfxRenderer::BW) {
    if (placeholders)
      renderWithImagePlaceholders(renderer, fontId, left, top);
    else
      render(renderer, fontId, left, top);
    return;
  }
  renderBoxBackgrounds(elements, renderer, left, top);
  renderFilteredPageElements(elements, renderer, fontId, left, top, isBorderBox);
  renderFilteredPageElements(elements, renderer, fontId, left, top, [](const PageElement& element) {
    return !isBorderBox(element) && element.getTag() != TAG_PageImage;
  });
  for (const auto& element : elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    if (line.hasRuledRow()) {
      const int y = top + line.rowBottom() - 1;
      if (y < bottom) renderer.drawRuledLine(left, right, y, shade);
      continue;
    }
    const auto* block = line.getBlock();
    if (!block || !block->wordCount()) continue;
    const int lineFont = block->blockFontId(fontId);
    const int height = renderer.getLineHeight(lineFont, lineCompression) + block->extraAscent(renderer, fontId) +
                       block->getRubyShift(renderer.getFontAscenderSize(lineFont));
    const int y = top + element->yPos + height - 1;
    if (height > 0 && y < bottom) renderer.drawRuledLine(left, right, y, shade);
  }
  // Composite images last so neither a placeholder nor a white illustration acquires notebook lines.
  if (!placeholders) {
    renderImages(renderer, fontId, left, top);
    return;
  }
  for (const auto& element : elements) {
    if (element->getTag() == TAG_PageImage)
      static_cast<const PageImage&>(*element).renderPlaceholder(renderer, left, top);
  }
}

void Page::renderImages(GfxRenderer& renderer, const int fontId, const int xOffset, const int yOffset) const {
  renderFilteredPageElements(elements, renderer, fontId, xOffset, yOffset,
                             [](const PageElement& element) { return element.getTag() == TAG_PageImage; });
}

void Page::renderWithImagePlaceholders(GfxRenderer& renderer, const int fontId, const int xOffset,
                                       const int yOffset) const {
  renderBoxBackgrounds(elements, renderer, xOffset, yOffset);
  renderFilteredPageElements(elements, renderer, fontId, xOffset, yOffset, isBorderBox);
  for (const auto& element : elements) {
    if (isBorderBox(*element)) continue;
    if (element->getTag() == TAG_PageImage) {
      static_cast<const PageImage&>(*element).renderPlaceholder(renderer, xOffset, yOffset);
    } else {
      element->render(renderer, fontId, xOffset, yOffset);
    }
  }
}

bool Page::serialize(HalFile& file) const {
  const uint16_t count = elements.size();
  if (!serialization::tryWritePod(file, count)) return false;

  for (const auto& el : elements) {
    uint8_t tag = el->getTag();
    if (tag == TAG_PageLine && static_cast<const PageLine&>(*el).hasRuledRow()) tag = RULED_LINE_TAG;
    if (!serialization::tryWritePod(file, tag)) return false;

    if (!el->serialize(file)) {
      return false;
    }
  }

  // Serialize footnotes (clamp to MAX_FOOTNOTES_PER_PAGE to match addFootnote/deserialize limits)
  const uint16_t fnCount = std::min<uint16_t>(footnotes.size(), MAX_FOOTNOTES_PER_PAGE);
  if (!serialization::tryWritePod(file, fnCount)) return false;
  for (uint16_t i = 0; i < fnCount; i++) {
    const auto& fn = footnotes[i];
    if (file.write(fn.number, sizeof(fn.number)) != sizeof(fn.number) ||
        file.write(fn.href, sizeof(fn.href)) != sizeof(fn.href)) {
      LOG_ERR("PGE", "Failed to write footnote");
      return false;
    }
  }

  const uint16_t linkCount = std::min<uint16_t>(links.size(), MAX_LINKS_PER_PAGE);
  if (!serialization::tryWritePod(file, linkCount)) return false;
  for (uint16_t i = 0; i < linkCount; i++) {
    const auto& link = links[i];
    if (file.write(link.href, sizeof(link.href)) != sizeof(link.href)) {
      LOG_ERR("PGE", "Failed to write link %u", i);
      return false;
    }
    if (!serialization::tryWritePod(file, link.x)) return false;
    if (!serialization::tryWritePod(file, link.y)) return false;
    if (!serialization::tryWritePod(file, link.width)) return false;
    if (!serialization::tryWritePod(file, link.height)) return false;
  }

  if (publisherPageMarkerCount > MAX_PUBLISHER_PAGE_MARKERS ||
      !serialization::tryWritePod(file, publisherPageMarkerCount)) {
    LOG_ERR("PGE", "Could not write publisher marker count");
    return false;
  }
  for (uint8_t i = 0; i < publisherPageMarkerCount; ++i) {
    const auto& marker = publisherPageMarkers[i];
    if (!serialization::tryWritePod(file, marker.y) ||
        file.write(marker.label, sizeof(marker.label)) != sizeof(marker.label)) {
      LOG_ERR("PGE", "Could not write publisher marker %u", i);
      return false;
    }
  }
  return true;
}

std::unique_ptr<Page> Page::deserialize(HalFile& file) {
  auto page = makeUniqueNoThrow<Page>();
  if (!page) {
    LOG_ERR("PGE", "Deserialization failed: could not allocate Page");
    return nullptr;
  }

  uint16_t count;
  if (!serialization::tryReadPod(file, count)) return nullptr;

  // Reserve up front so a page load costs one allocation for the element vector
  // instead of a grow-copy-free cycle every doubling. `count` is untrusted (it
  // comes straight off the SD cache), so clamp it: a real page holds a few dozen
  // elements, while a corrupt header could ask for 65535 * sizeof(unique_ptr) and
  // abort() on the failed allocation (vector's operator new is throwing, and this
  // firmware builds with -fno-exceptions). Under-reserving is harmless -- the
  // push_back path below still grows normally.
  static constexpr uint16_t RESERVE_CAP = 256;
  page->elements.reserve(std::min(count, RESERVE_CAP));

  for (uint16_t i = 0; i < count; i++) {
    uint8_t tag;
    if (!serialization::tryReadPod(file, tag)) return nullptr;

    if (tag == TAG_PageLine || tag == RULED_LINE_TAG) {
      auto pl = PageLine::deserialize(file, tag == RULED_LINE_TAG);
      if (!pl) {
        return nullptr;
      }
      page->elements.push_back(std::move(pl));
    } else if (tag == TAG_PageImage) {
      auto pi = PageImage::deserialize(file);
      if (!pi) {
        return nullptr;
      }
      page->elements.push_back(std::move(pi));
    } else if (tag == TAG_PageHorizontalRule) {
      auto rule = PageHorizontalRule::deserialize(file);
      if (!rule) {
        return nullptr;
      }
      page->elements.push_back(std::move(rule));
    } else if (tag == TAG_PageDropCap) {
      auto dropCap = PageDropCap::deserialize(file);
      if (!dropCap) {
        return nullptr;
      }
      page->elements.push_back(std::move(dropCap));
    } else if (tag == TAG_PageBorderBox) {
      auto box = PageBorderBox::deserialize(file);
      if (!box) {
        return nullptr;
      }
      page->elements.push_back(std::move(box));
    } else {
      LOG_ERR("PGE", "Deserialization failed: Unknown tag %u", tag);
      return nullptr;
    }
  }

  // Deserialize footnotes
  uint16_t fnCount;
  if (!serialization::tryReadPod(file, fnCount)) return nullptr;
  if (fnCount > MAX_FOOTNOTES_PER_PAGE) {
    LOG_ERR("PGE", "Invalid footnote count %u", fnCount);
    return nullptr;
  }
  page->footnotes.resize(fnCount);
  for (uint16_t i = 0; i < fnCount; i++) {
    auto& entry = page->footnotes[i];
    if (file.read(entry.number, sizeof(entry.number)) != sizeof(entry.number) ||
        file.read(entry.href, sizeof(entry.href)) != sizeof(entry.href)) {
      LOG_ERR("PGE", "Failed to read footnote %u", i);
      return nullptr;
    }
    entry.number[sizeof(entry.number) - 1] = '\0';
    entry.href[sizeof(entry.href) - 1] = '\0';
  }

  uint16_t linkCount;
  if (!serialization::tryReadPod(file, linkCount)) return nullptr;
  if (linkCount > MAX_LINKS_PER_PAGE) {
    LOG_ERR("PGE", "Invalid link count %u", linkCount);
    return nullptr;
  }
  page->links.resize(linkCount);
  for (uint16_t i = 0; i < linkCount; i++) {
    auto& link = page->links[i];
    if (file.read(link.href, sizeof(link.href)) != sizeof(link.href)) {
      LOG_ERR("PGE", "Failed to read link %u", i);
      return nullptr;
    }
    link.href[sizeof(link.href) - 1] = '\0';
    if (!serialization::tryReadPod(file, link.x) || !serialization::tryReadPod(file, link.y) ||
        !serialization::tryReadPod(file, link.width) || !serialization::tryReadPod(file, link.height))
      return nullptr;
    if (link.href[0] == '\0' || link.width <= 0 || link.height <= 0) {
      LOG_ERR("PGE", "Invalid link geometry %u", i);
      return nullptr;
    }
  }

  if (!serialization::tryReadPod(file, page->publisherPageMarkerCount) ||
      page->publisherPageMarkerCount > MAX_PUBLISHER_PAGE_MARKERS) {
    LOG_ERR("PGE", "Invalid publisher marker count");
    return nullptr;
  }
  for (uint8_t i = 0; i < page->publisherPageMarkerCount; ++i) {
    auto& marker = page->publisherPageMarkers[i];
    if (!serialization::tryReadPod(file, marker.y) || marker.y < 0 ||
        file.read(marker.label, sizeof(marker.label)) != sizeof(marker.label)) {
      LOG_ERR("PGE", "Invalid publisher marker %u", i);
      return nullptr;
    }
    if (!marker.label[0] || marker.label[sizeof(marker.label) - 1] != '\0') {
      LOG_ERR("PGE", "Invalid publisher label %u", i);
      return nullptr;
    }
  }
  return page;
}
