#include <Epub/Page.h>
#include <Epub/parsers/ChapterHtmlSlimParser.h>
#include <GfxRenderer.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <vector>

namespace {
struct ReferenceParse {
  uint32_t resolved = 0;
  uint32_t length = 0;
  std::vector<uint32_t> pageOffsets;
};
ReferenceParse parseReference(const std::string& html, std::optional<uint32_t> target, int width = 96) {
  const std::string path =
      (std::filesystem::temp_directory_path() /
       (std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()) + "-reference.html"))
          .string();
  std::ofstream(path) << html;
  GfxRenderer renderer;
  ReferenceParse result;
  ChapterHtmlSlimParser parser(
      nullptr, path, renderer, 0, 1, false, 0, width, 48, false, false,
      [&](std::unique_ptr<Page>, auto, auto, uint32_t offset) { result.pageOffsets.push_back(offset); }, true, "", "");
  if (target) parser.setReferenceCharacterTarget(*target);
  EXPECT_TRUE(parser.parseAndBuildPages());
  result.resolved = parser.referenceTargetOffset();
  result.length = parser.getVisibleTextLength();
  std::filesystem::remove(path);
  return result;
}
}  // namespace

TEST(ReferenceCharacters, CollapsesWhitespaceAndExcludesMarkupWithoutChangingNativeOffsets) {
  const std::string html =
      "<html><head><title>noise</title></head><body>A   "
      "B&#160;C<svg>skip</svg>D<ruby>X<rt>xy</rt></ruby>End</body></html>";
  EXPECT_EQ(parseReference(html, 0).resolved, 0u);
  EXPECT_EQ(parseReference(html, 1).resolved, 4u);
  EXPECT_EQ(parseReference(html, 2).resolved, 4u);
  EXPECT_EQ(parseReference(html, 3).resolved, 6u);
  EXPECT_EQ(parseReference(html, 4).resolved, 6u);
  EXPECT_EQ(parseReference(html, 5).resolved, 11u);
  EXPECT_EQ(parseReference(html, 7).resolved, 13u);
  EXPECT_EQ(parseReference(html, 9).resolved, 15u);
}

TEST(ReferenceCharacters, CountsUnicodeCodepointsAndEcmascriptWhitespace) {
  const std::string html = "<html><body>  一&#x2009;&#x202F;二😀三  </body></html>";
  EXPECT_EQ(parseReference(html, 0).resolved, 2u);
  EXPECT_EQ(parseReference(html, 1).resolved, 5u);
  EXPECT_EQ(parseReference(html, 3).resolved, 6u);
  EXPECT_EQ(parseReference(html, 4).resolved, 7u);
  const auto end = parseReference(html, 1000);
  EXPECT_EQ(end.resolved, end.length);
}

TEST(ReferenceCharacters, HiddenTextAndTablesRetainSourceCoordinates) {
  const std::string html =
      "<html><body><p>A<span hidden='hidden'>hidden</span>B</p>"
      "<table><tr><td>C</td><td>D</td></tr></table><p>E</p></body></html>";
  EXPECT_EQ(parseReference(html, 7).resolved, 7u);
  EXPECT_EQ(parseReference(html, 8).resolved, 8u);
  EXPECT_EQ(parseReference(html, 10).resolved, 10u);
}

TEST(ReferenceCharacters, LayoutChoicesDoNotChangeTargetOrStoredSourceOffsets) {
  std::string html = "<html><body><p>";
  for (int i = 0; i < 100; ++i) html += "one two three four ";
  html += "</p></body></html>";
  const auto narrow = parseReference(html, 200, 80);
  const auto wide = parseReference(html, 200, 240);
  const auto plain = parseReference(html, std::nullopt, 80);
  EXPECT_EQ(narrow.resolved, 200u);
  EXPECT_EQ(wide.resolved, 200u);
  EXPECT_NE(narrow.pageOffsets.size(), wide.pageOffsets.size());
  EXPECT_EQ(narrow.pageOffsets, plain.pageOffsets);
  EXPECT_EQ(narrow.length, plain.length);
}
