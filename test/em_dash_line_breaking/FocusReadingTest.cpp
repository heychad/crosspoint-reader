#include <Epub/ParsedText.h>
#include <Epub/blocks/TextBlock.h>
#include <GfxRenderer.h>
#include <MiniBidi/BidiUtils.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>

TEST(FocusReading, PreservesLetterOrderAndRunPlacement) {
  for (const bool rtlParagraph : {false, true}) {
    for (const int8_t tracking : {0, 2}) {
      for (const bool focus : {false, true}) {
        for (const auto style : {EpdFontFamily::REGULAR, EpdFontFamily::ITALIC, EpdFontFamily::BOLD}) {
          for (const char* word : {"שלום", "בראשית", "התלמידים", "reading", "١٢٣٤"}) {
            SCOPED_TRACE(word);
            GfxRenderer renderer;
            renderer.boldGlyphAdvance = 11;
            BlockStyle blockStyle;
            blockStyle.isRtl = rtlParagraph;
            blockStyle.directionDefined = true;
            blockStyle.characterSpacing = tracking;
            ParsedText text(false, focus, blockStyle, 0);
            text.addWord(word, style);
            text.layoutAndExtractLines(
                renderer, 0, 400, [&](auto block, auto) { block->render(renderer, 0, 0, 0); }, true, tracking);
            ASSERT_FALSE(renderer.textDraws.empty());
            std::sort(renderer.textDraws.begin(), renderer.textDraws.end(),
                      [](const auto& a, const auto& b) { return a.x < b.x; });
            std::string actual;
            int nextX = renderer.textDraws.front().x;
            for (const auto& draw : renderer.textDraws) {
              EXPECT_EQ(draw.x, nextX);
              nextX += renderer.getTextAdvanceX(0, draw.text.c_str(), draw.style, tracking) + tracking;
              std::string visual;
              ASSERT_TRUE(BidiUtils::applyBidiVisual(draw.text.c_str(), visual, static_cast<int>(draw.direction)));
              actual += visual;
            }
            std::string expected;
            ASSERT_TRUE(BidiUtils::applyBidiVisual(word, expected));
            EXPECT_EQ(actual, expected);
            if (focus && style != EpdFontFamily::BOLD) {
              ASSERT_EQ(renderer.textDraws.size(), 2u);
              const bool rtlWord = BidiUtils::startsWithRtl(word);
              EXPECT_TRUE(renderer.textDraws[rtlWord ? 1 : 0].style & EpdFontFamily::BOLD);
              EXPECT_FALSE(renderer.textDraws[rtlWord ? 0 : 1].style & EpdFontFamily::BOLD);
              if (style == EpdFontFamily::ITALIC) {
                for (const auto& draw : renderer.textDraws) EXPECT_TRUE(draw.style & EpdFontFamily::ITALIC);
              }
            }
          }
        }
      }
    }
  }
}

TEST(GuideReading, MarksOnlySpaceSeparatedWordsAndPreservesSourceText) {
  for (bool enabled : {false, true}) {
    GfxRenderer renderer;
    ParsedText text(false, false, {}, 0);
    text.setGuideReading(enabled);
    text.addWord("read", EpdFontFamily::REGULAR, false, false, 0);
    text.addWord("ing", EpdFontFamily::ITALIC, false, true, 4);
    text.addWord(",", EpdFontFamily::REGULAR, false, true, 7);
    text.addWord("now", EpdFontFamily::REGULAR, false, false, 9);
    size_t lines = 0;
    text.layoutAndExtractLines(
        renderer, 0, 250,
        [&](auto block, auto) {
          ++lines;
          ASSERT_EQ(block->wordCount(), 4);
          const char* words[] = {"read", "ing", ",", "now"};
          const uint32_t starts[] = {0, 4, 7, 9};
          for (size_t i = 0; i < 4; ++i) {
            EXPECT_STREQ(block->wordText(i), words[i]);
            EXPECT_EQ(block->wordSourceRange(i).start, starts[i]);
            EXPECT_EQ(block->wordSourceRange(i).end, starts[i] + strlen(words[i]));
          }
          block->render(renderer, 0, 0, 0);
          size_t dots = 0;
          for (const auto& draw : renderer.textDraws) {
            if (draw.text != "·") continue;
            ++dots;
            EXPECT_EQ(draw.x, block->wordXpos(3) - 12);
          }
          EXPECT_EQ(dots, enabled ? 1u : 0u);
        },
        true);
    EXPECT_EQ(lines, 1u);
  }
}

TEST(GuideReading, WrapsWithoutOrphanDots) {
  for (bool enabled : {false, true}) {
    GfxRenderer renderer;
    ParsedText text(false, false, {}, 0);
    text.setGuideReading(enabled);
    for (uint32_t start : {0u, 4u}) text.addWord("one", EpdFontFamily::REGULAR, false, false, start);
    size_t lines = 0;
    text.layoutAndExtractLines(
        renderer, 0, 55,
        [&](auto block, auto) {
          ++lines;
          EXPECT_EQ(block->wordCount(), enabled ? 1 : 2);
          block->render(renderer, 0, 0, 0);
        },
        true);
    EXPECT_EQ(lines, enabled ? 2u : 1u);
    for (const auto& draw : renderer.textDraws) EXPECT_NE(draw.text, "·");
  }
}

TEST(GuideReading, CachedLinesPreserveDotsAndRejectDamagedCoordinates) {
  GfxRenderer renderer;
  ParsedText text(false, false, {}, 0);
  text.setGuideReading(true);
  text.addWord("a", EpdFontFamily::REGULAR);
  text.addWord("b", EpdFontFamily::REGULAR);
  const auto path =
      std::filesystem::temp_directory_path() /
      ("crosspoint-guided-line-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  text.layoutAndExtractLines(
      renderer, 0, 100,
      [&](auto block, auto) {
        HalFile file;
        ASSERT_TRUE(file.open(path.c_str(), "wb"));
        ASSERT_TRUE(block->serialize(file));
        ASSERT_TRUE(file.close());
        ASSERT_TRUE(file.open(path.c_str(), "rb"));
        auto cached = TextBlock::deserialize(file);
        ASSERT_TRUE(cached);
        ASSERT_EQ(cached->wordCount(), 2);
        cached->render(renderer, 0, 0, 0);
        ASSERT_EQ(renderer.textDraws.size(), 3u);
        EXPECT_EQ(renderer.textDraws.back().text, "·");
        EXPECT_EQ(renderer.textDraws.back().x, 12);
        ASSERT_TRUE(file.close());
        const auto length = std::filesystem::file_size(path);
        ASSERT_GE(length, 5u);
        for (uint8_t badCount : {0, 2}) {
          ASSERT_TRUE(file.open(path.c_str(), "r+b"));
          ASSERT_TRUE(file.seek(length - 4));
          ASSERT_EQ(file.write(&badCount, 1), 1u);
          ASSERT_TRUE(file.close());
          ASSERT_TRUE(file.open(path.c_str(), "rb"));
          EXPECT_EQ(TextBlock::deserialize(file), nullptr);
          ASSERT_TRUE(file.close());
        }
        ASSERT_TRUE(file.open(path.c_str(), "wb"));
        ASSERT_TRUE(block->serialize(file));
        ASSERT_TRUE(file.close());
        std::filesystem::resize_file(path, length - 1);
        ASSERT_TRUE(file.open(path.c_str(), "rb"));
        EXPECT_EQ(TextBlock::deserialize(file), nullptr);
        ASSERT_TRUE(file.close());
      },
      true);
  EXPECT_TRUE(std::filesystem::remove(path));
}

TEST(GuideReading, AvoidsDotsInsideCjkWordsAndAcrossReversedBidiRuns) {
  for (bool rtl : {false, true}) {
    GfxRenderer renderer;
    BlockStyle style;
    style.directionDefined = true;
    style.isRtl = rtl;
    ParsedText text(false, true, style, 0);
    text.setGuideReading(true);
    text.addWord(rtl ? "שלום" : "日本語", EpdFontFamily::REGULAR);
    text.addWord(rtl ? "עולם" : "読む", EpdFontFamily::REGULAR);
    text.layoutAndExtractLines(renderer, 0, 300, [&](auto block, auto) { block->render(renderer, 0, 0, 0); }, true);
    const auto dots = std::count_if(renderer.textDraws.begin(), renderer.textDraws.end(),
                                    [](const auto& draw) { return draw.text == "·"; });
    EXPECT_EQ(dots, rtl ? 0 : 1);
  }
}
