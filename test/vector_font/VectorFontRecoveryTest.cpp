#include <TtfEpdFont.h>
#include <esp_heap_caps.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

class VectorFontRecoveryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::ifstream input(FONT_FIXTURE, std::ios::binary);
    ASSERT_TRUE(input);
    bytes.assign(std::istreambuf_iterator<char>(input), {});
    font.addResidentSource(TtfEpdFont::Regular, bytes.data(), bytes.size());
  }
  void TearDown() override { availableFontHeap = 1024 * 1024; }

  static unsigned long read(void* ctx, unsigned long offset, unsigned char* out, unsigned long count) {
    auto& self = *static_cast<VectorFontRecoveryTest*>(ctx);
    if (self.failReads || offset >= self.bytes.size()) return 0;
    const auto size = std::min<unsigned long>(count, self.bytes.size() - offset);
    if (size) std::memcpy(out, self.bytes.data() + offset, size);
    return size;
  }

  std::vector<uint8_t> bytes;
  TtfEpdFont font;
  bool failReads = false;
};

TEST_F(VectorFontRecoveryTest, SpacesAndReplacementGlyphsCompleteForEveryStyle) {
  ASSERT_TRUE(font.load(18));
  auto family = font.family();
  for (auto style : {EpdFontFamily::REGULAR, EpdFontFamily::BOLD, EpdFontFamily::ITALIC, EpdFontFamily::BOLD_ITALIC}) {
    ASSERT_FALSE(family.hasCodepoint(0x10ffff, style));
    const auto* replacement = family.getGlyph(0x10ffff, style);
    ASSERT_NE(replacement, nullptr);
    EXPECT_GT(replacement->dataLength, 0u);
    const auto* space = family.getGlyph(' ', style);
    ASSERT_NE(space, nullptr);
    EXPECT_GT(space->advanceX, 0u);
    EXPECT_FALSE(font.takeGlyphFailure());
  }
}

TEST_F(VectorFontRecoveryTest, BitmapThatCannotFitKeepsMetricsAndReportsEachFailedDraw) {
  ASSERT_TRUE(font.load(18, true, 1));
  for (int pass = 0; pass < 2; ++pass) {
    const auto* glyph = font.family().getGlyph('W', EpdFontFamily::REGULAR);
    ASSERT_NE(glyph, nullptr);
    EXPECT_GT(glyph->advanceX, 0u);
    EXPECT_EQ(glyph->dataLength, 0u);
    EXPECT_TRUE(font.takeGlyphFailure());
    EXPECT_FALSE(font.takeGlyphFailure());
  }
}

TEST_F(VectorFontRecoveryTest, GlyphTableAllocationFailureClearsAfterRetry) {
  ASSERT_TRUE(font.load(18));
  availableFontHeap = 0;
  EXPECT_EQ(font.family().getGlyph('W', EpdFontFamily::REGULAR), nullptr);
  EXPECT_TRUE(font.takeGlyphFailure());
  availableFontHeap = 1024 * 1024;
  font.releaseResidentCaches();
  const auto* glyph = font.family().getGlyph('W', EpdFontFamily::REGULAR);
  ASSERT_NE(glyph, nullptr);
  EXPECT_GT(glyph->dataLength, 0u);
  EXPECT_FALSE(font.takeGlyphFailure());
}

TEST_F(VectorFontRecoveryTest, BrokenStreamedItalicFaceRecoversAfterCacheRelease) {
  font.addStreamSource(TtfEpdFont::Italic, &read, this, bytes.size());
  ASSERT_TRUE(font.load(18));
  failReads = true;
  EXPECT_EQ(font.family().getGlyph('W', EpdFontFamily::ITALIC), nullptr);
  EXPECT_TRUE(font.takeGlyphFailure());
  failReads = false;
  font.releaseResidentCaches();
  const auto* glyph = font.family().getGlyph('W', EpdFontFamily::ITALIC);
  ASSERT_NE(glyph, nullptr);
  EXPECT_GT(glyph->dataLength, 0u);
  EXPECT_FALSE(font.takeGlyphFailure());
}

TEST_F(VectorFontRecoveryTest, InterruptedGlyphReadOnAnOpenFaceRecovers) {
  font.addStreamSource(TtfEpdFont::Regular, &read, this, bytes.size());
  ASSERT_TRUE(font.load(18));
  auto family = font.family();
  ASSERT_TRUE(family.hasCodepoint('W'));
  failReads = true;
  family.getGlyph('W');
  EXPECT_TRUE(font.takeGlyphFailure());
  failReads = false;
  font.releaseResidentCaches();
  const auto* glyph = family.getGlyph('W');
  ASSERT_NE(glyph, nullptr);
  EXPECT_GT(glyph->dataLength, 0u);
  EXPECT_FALSE(font.takeGlyphFailure());
}

TEST_F(VectorFontRecoveryTest, BitmapAllocationFailureRetriesWithoutChangingTheFontSize) {
  ASSERT_TRUE(font.load(18));
  availableFontHeap = 2048;  // Room for glyph tables, below the bitmap arena's first 4096-byte allocation.
  auto family = font.family();
  const auto* failed = family.getGlyph('W');
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(failed->dataLength, 0u);
  const auto advance = failed->advanceX;
  EXPECT_GT(advance, 0u);
  EXPECT_TRUE(font.takeGlyphFailure());

  availableFontHeap = 1024 * 1024;
  font.releaseResidentCaches();
  const auto* recovered = family.getGlyph('W');
  ASSERT_NE(recovered, nullptr);
  EXPECT_EQ(recovered->advanceX, advance);
  EXPECT_GT(recovered->dataLength, 0u);
  EXPECT_FALSE(font.takeGlyphFailure());
}

TEST_F(VectorFontRecoveryTest, StreamedOpenTypeCffRendersVisibleAndMissingCharacters) {
  std::ifstream input(OTF_FIXTURE, std::ios::binary);
  ASSERT_TRUE(input);
  bytes.assign(std::istreambuf_iterator<char>(input), {});
  font.addStreamSource(TtfEpdFont::Regular, &read, this, bytes.size());
  ASSERT_TRUE(font.load(18));
  auto family = font.family();
  for (uint32_t cp : {uint32_t('W'), 0x10ffffu}) {
    const auto* glyph = family.getGlyph(cp, EpdFontFamily::BOLD_ITALIC);
    ASSERT_NE(glyph, nullptr);
    EXPECT_GT(glyph->dataLength, 0u);
    EXPECT_FALSE(font.takeGlyphFailure());
  }
}
