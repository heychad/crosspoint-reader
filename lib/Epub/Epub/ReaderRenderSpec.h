#pragma once
#include <cstdint>

#include "EpubRenderMode.h"
#include "ParagraphIndentMode.h"

// The resolved text-rendering configuration a reader hands to the layout
// engine. Section-cache validation keys on every field: a section file built
// with a different spec is discarded and rebuilt.
//
// Build one via CrossPointSettings::readerRenderSpec(width, height), which
// fills every field: the settings-derived ones from the store, the viewport
// from the caller. Taking the viewport as arguments is what keeps a spec from
// existing in a half-filled state — the 0 defaults below are a last-resort
// backstop (a 0x0 viewport lays out nothing), not an invitation to omit it.
struct ReaderRenderSpec {
  int fontId = 0;
  float lineCompression = 1.0f;  // Multiplier of font size in pixels, independent of advanceY.
  bool extraParagraphSpacing = false;
  uint8_t paragraphIndentSpaces = 2;
  ParagraphIndentMode paragraphIndentMode = ParagraphIndentMode::FixedSpaces;
  int8_t characterSpacing = 0;
  uint8_t wordSpacingPercent = 100;
  uint8_t paragraphAlignment = 0;
  uint16_t viewportWidth = 0;
  uint16_t viewportHeight = 0;
  bool hyphenationEnabled = false;
  uint32_t hyphenationIdentity = 0;  // Zero uses the original built-in layout signature.
  bool embeddedStyle = true;
  uint8_t imageRendering = 0;
  bool focusReadingEnabled = false;
  EpubRenderMode renderMode = EpubRenderMode::Default;
  bool guideReadingEnabled = false;
  bool ruledRows = false;
  // The guide-dot byte in v86 section headers also carries the ruled-row flag.
  uint8_t rowFlags() const { return (guideReadingEnabled ? 1 : 0) | (ruledRows ? 2 : 0); }
};

// Stable signature for clipping anchors. Page-local word ordinals are valid
// only for the exact layout that produced them.
inline uint32_t readerRenderSpecSignature(const ReaderRenderSpec& spec) {
  uint32_t signature = 2166136261U;
  const auto mix = [&signature](const uint32_t value) {
    signature ^= value;
    signature *= 16777619U;
  };
  // Bump when the same spec values lay out differently, so old clipping word ranges stop matching.
  constexpr uint32_t LAYOUT_SIGNATURE_VERSION = 6;
  mix(LAYOUT_SIGNATURE_VERSION);
  mix(static_cast<uint32_t>(spec.fontId));
  mix(static_cast<uint32_t>(spec.lineCompression * 1000.0f));
  mix(spec.extraParagraphSpacing);
  mix(spec.paragraphIndentSpaces);
  mix(static_cast<uint8_t>(spec.paragraphIndentMode));
  mix(static_cast<uint8_t>(spec.characterSpacing));
  mix(spec.wordSpacingPercent);
  mix(spec.paragraphAlignment);
  mix(spec.viewportWidth);
  mix(spec.viewportHeight);
  mix(spec.hyphenationEnabled);
  if (spec.hyphenationEnabled && spec.hyphenationIdentity) mix(spec.hyphenationIdentity);
  mix(spec.embeddedStyle);
  mix(spec.imageRendering);
  mix(spec.focusReadingEnabled);
  if (spec.renderMode != EpubRenderMode::Default) mix(static_cast<uint8_t>(spec.renderMode));
  // Preserve existing clipping anchors when guide dots are off.
  if (spec.guideReadingEnabled) mix(0x47444F54U);
  if (spec.ruledRows) mix(0x52554C45U);
  return signature == 0 ? 1 : signature;
}
