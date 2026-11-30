#include <Epub/Page.h>
#include <Epub/parsers/ChapterHtmlSlimParser.h>
#include <GfxRenderer.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "personalization/PublisherPageRenderer.h"
#include "personalization/ReaderPageLayout.h"

namespace {
struct ParsedPages {
  std::vector<std::unique_ptr<Page>> pages;
  std::vector<uint32_t> offsets;
};

class PublisherPages : public testing::Test {
 protected:
  GfxRenderer renderer;
  std::vector<std::filesystem::path> files;
  std::string filePath() {
    auto path = std::filesystem::temp_directory_path() /
                (std::string("publisher-") + testing::UnitTest::GetInstance()->current_test_info()->name() + "-" +
                 std::to_string(files.size()));
    files.push_back(path);
    return path.string();
  }
  ParsedPages parse(const std::string& body, int width = 160, int height = 80,
                    EpubRenderMode mode = EpubRenderMode::Default, bool ruled = false) {
    const std::string path = filePath();
    std::ofstream(path) << "<html><body>" << body << "</body></html>";
    ParsedPages result;
    ChapterHtmlSlimParser parser{nullptr,
                                 path,
                                 renderer,
                                 0,
                                 1,
                                 false,
                                 0,
                                 static_cast<uint16_t>(width),
                                 static_cast<uint16_t>(height),
                                 false,
                                 false,
                                 [&](std::unique_ptr<Page> page, auto, auto, uint32_t offset) {
                                   result.pages.push_back(std::move(page));
                                   result.offsets.push_back(offset);
                                 },
                                 true,
                                 "",
                                 ""};
    parser.setRenderMode(mode);
    parser.setRuledRows(ruled);
    EXPECT_TRUE(parser.parseAndBuildPages());
    return result;
  }
  std::vector<std::string> labels(const ParsedPages& parsed) {
    std::vector<std::string> result;
    for (const auto& page : parsed.pages)
      for (uint8_t i = 0; i < page->publisherPageMarkerCount; ++i)
        result.emplace_back(page->publisherPageMarkers[i].label);
    return result;
  }
  std::string words(const ParsedPages& parsed) {
    std::string result;
    for (const auto& page : parsed.pages)
      for (const auto& element : page->elements) {
        if (element->getTag() != TAG_PageLine) continue;
        const auto* block = static_cast<const PageLine&>(*element).getBlock();
        for (uint16_t i = 0; i < block->wordCount(); ++i) {
          result += block->wordText(i);
          result += '|';
        }
      }
    return result;
  }
  void TearDown() override {
    for (const auto& file : files) std::filesystem::remove(file);
  }
};
}  // namespace

TEST_F(PublisherPages, RuledParagraphsKeepWordOffsetsAndLinkTargetsThroughCacheReload) {
  std::string body;
  for (int i = 0; i < 9; ++i) {
    body += "<p style='margin:0'>first <a href='#target'>linked</a> third fourth fifth sixth seventh.</p>";
  }
  const int height = 64;
  const auto plain = parse(body, 100, height);
  auto ruled = parse(body, 100, height, EpubRenderMode::Default, true);
  ASSERT_GT(ruled.pages.size(), plain.pages.size());
  EXPECT_EQ(words(plain), words(ruled));
  auto offsets = [](const ParsedPages& pages) {
    std::vector<std::pair<uint32_t, uint32_t>> result;
    for (const auto& page : pages.pages) {
      for (const auto& element : page->elements) {
        if (element->getTag() != TAG_PageLine) continue;
        const auto& block = *static_cast<const PageLine&>(*element).getBlock();
        for (uint16_t i = 0; i < block.wordCount(); ++i) {
          const auto range = block.wordSourceRange(i);
          result.emplace_back(range.start, range.end);
        }
      }
    }
    return result;
  };
  const auto expected = offsets(plain);
  EXPECT_FALSE(expected.empty());
  EXPECT_EQ(offsets(ruled), expected);
  int linkedWords = 0;
  for (auto& page : ruled.pages) {
    const std::string path = filePath();
    {
      HalFile output;
      ASSERT_TRUE(output.open(path.c_str(), "wb"));
      ASSERT_TRUE(page->serialize(output));
    }
    HalFile input;
    ASSERT_TRUE(input.open(path.c_str(), "rb"));
    auto cached = Page::deserialize(input);
    ASSERT_NE(cached, nullptr);
    ASSERT_EQ(cached->elements.size(), page->elements.size());
    ASSERT_EQ(cached->links.size(), page->links.size());
    int previousBottom = 0;
    for (size_t j = 0; j < page->elements.size(); ++j) {
      ASSERT_EQ(page->elements[j]->getTag(), TAG_PageLine);
      ASSERT_EQ(cached->elements[j]->getTag(), TAG_PageLine);
      const auto& original = static_cast<const PageLine&>(*page->elements[j]);
      const auto& line = static_cast<const PageLine&>(*cached->elements[j]);
      EXPECT_TRUE(line.hasRuledRow());
      EXPECT_EQ(line.yPos, original.yPos);
      EXPECT_EQ(line.rowTop(), original.rowTop());
      EXPECT_EQ(line.rowBottom(), original.rowBottom());
      EXPECT_GE(line.rowTop(), previousBottom);
      EXPECT_LE(line.rowBottom(), height);
      previousBottom = line.rowBottom();
      const auto& block = *line.getBlock();
      for (uint16_t i = 0; i < block.wordCount(); ++i) {
        if (std::string(block.wordText(i)) != "linked") continue;
        const int x = line.xPos + block.wordXpos(i);
        const int y = (line.rowTop() + line.rowBottom()) / 2;
        EXPECT_TRUE(std::any_of(cached->links.begin(), cached->links.end(), [&](const PageLink& hit) {
          return std::string(hit.href) == "#target" && x >= hit.x && x < hit.x + hit.width && y >= hit.y &&
                 y < hit.y + hit.height && hit.y >= line.rowTop() && hit.y + hit.height <= line.rowBottom();
        }));
        ++linkedWords;
      }
    }
    page = std::move(cached);
  }
  EXPECT_EQ(linkedWords, 9);
  EXPECT_EQ(offsets(ruled), expected);
  EXPECT_EQ(words(ruled), words(plain));
}

TEST_F(PublisherPages, RuledTableKeepsCellsTogetherAcrossPages) {
  const std::string body =
      "<table><tr><td>one</td><td>two</td></tr>"
      "<tr><td>three</td><td>four</td></tr>"
      "<tr><td>five</td><td>six</td></tr></table>";
  const auto parsed = parse(body, 240, 50, EpubRenderMode::Default, true);
  ASSERT_GE(parsed.pages.size(), 2u);
  int rows = 0;
  for (const auto& page : parsed.pages) {
    const PageLine* first = nullptr;
    for (const auto& element : page->elements) {
      if (element->getTag() != TAG_PageLine) continue;
      const auto& cell = static_cast<const PageLine&>(*element);
      ASSERT_TRUE(cell.hasRuledRow());
      EXPECT_LE(cell.rowBottom(), 50);
      if (!first) {
        first = &cell;
      } else {
        EXPECT_EQ(first->rowTop(), cell.rowTop());
        EXPECT_LT(first->xPos, cell.xPos);
        first = nullptr;
        ++rows;
      }
    }
    EXPECT_EQ(first, nullptr);
  }
  EXPECT_EQ(rows, 3);
}

TEST_F(PublisherPages, InvalidRuledRowHeightAndTruncatedOffsetRejectCachedPage) {
  auto parsed = parse("<p>word</p>", 100, 64, EpubRenderMode::Default, true);
  ASSERT_EQ(parsed.pages.size(), 1u);
  const std::string path = filePath();
  for (bool truncate : {false, true}) {
    {
      HalFile out;
      ASSERT_TRUE(out.open(path.c_str(), "wb"));
      ASSERT_TRUE(parsed.pages.front()->serialize(out));
    }
    constexpr size_t heightAt = sizeof(uint16_t) + sizeof(uint8_t) + 2 * sizeof(int16_t);
    if (truncate) {
      std::filesystem::resize_file(path, heightAt + sizeof(int16_t) + 1);
    } else {
      std::fstream bytes(path, std::ios::in | std::ios::out | std::ios::binary);
      ASSERT_TRUE(bytes.seekp(heightAt));
      const char zero[2] = {};
      ASSERT_TRUE(bytes.write(zero, sizeof(zero)));
    }
    HalFile in;
    ASSERT_TRUE(in.open(path.c_str(), "rb"));
    EXPECT_EQ(Page::deserialize(in), nullptr);
  }
}

TEST_F(PublisherPages, LightModeSkipsDecorationAndKeepsTheWordJoined) {
  const std::string body = "<p>inter<span epub:type='pagebreak' title='9'>hidden</span>national</p>";
  const auto balanced = parse(body, 160, 80, EpubRenderMode::Balanced);
  const auto light = parse(body, 160, 80, EpubRenderMode::Light);
  EXPECT_EQ(labels(balanced), std::vector<std::string>{"9"});
  EXPECT_TRUE(labels(light).empty());
  EXPECT_EQ(words(light), "international|");
  EXPECT_EQ(words(balanced), words(light));
}

TEST_F(PublisherPages, ExtractsTokenizedMarkersAndHiddenLabelsWithoutChangingText) {
  auto parsed = parse(
      "<p>alpha <span role='note doc-pagebreak' title='12'>hidden</span> beta "
      "<span epub:type='pagebreak other' aria-label='xiii' style='display:none'/> gamma "
      "<span role='not-doc-pagebreak'>visible</span></p>");
  EXPECT_EQ(labels(parsed), (std::vector<std::string>{"12", "xiii"}));
  EXPECT_EQ(words(parsed), "alpha|beta|gamma|visible|");
}

TEST_F(PublisherPages, InlineMarkerPreservesJoinedWordAndPageOffsets) {
  auto plain = parse("<p>prefixsuffix and some more words after this</p>", 96, 48);
  auto marked =
      parse("<p>prefix<span role='doc-pagebreak' title='1'/>suffix and some more words after this</p>", 96, 48);
  EXPECT_EQ(words(marked), words(plain));
  EXPECT_EQ(marked.offsets, plain.offsets);
  EXPECT_EQ(labels(marked), (std::vector<std::string>{"1"}));
}

TEST_F(PublisherPages, HiddenInlineTextDoesNotMoveLabelsBelowJoinedWords) {
  for (const char* body : {"<p>aaaaa<span role='doc-pagebreak' title='1'>hiddenlong</span>"
                           "<span role='doc-pagebreak' title='2'/>bbbbb</p>",
                           "<p>prefix<span hidden='hidden'>verylonghidden</span>"
                           "<span role='doc-pagebreak' title='2'/>suffix</p>"}) {
    const auto parsed = parse(body, 200, 80);
    ASSERT_EQ(parsed.pages.size(), 1U);
    const auto& page = *parsed.pages[0];
    ASSERT_GT(page.publisherPageMarkerCount, 0);
    for (uint8_t i = 0; i < page.publisherPageMarkerCount; ++i) EXPECT_EQ(page.publisherPageMarkers[i].y, 0);
  }
}

TEST_F(PublisherPages, HiddenGapCoordinatesFollowWrappedCjkText) {
  const auto parsed = parse(
      "<p>一二三四<span hidden='hidden'>hiddenlong</span>"
      "<span role='doc-pagebreak' title='3'/>五六七八九十</p>",
      32, 80);
  ASSERT_EQ(parsed.pages.size(), 1U);
  ASSERT_EQ(parsed.pages[0]->publisherPageMarkerCount, 1);
  EXPECT_EQ(parsed.pages[0]->publisherPageMarkers[0].y, 16);
}

TEST_F(PublisherPages, FollowsLineAcrossPageBreakAndBoundsDenseMarkers) {
  std::string body = "<p>";
  for (int i = 1; i <= 80; ++i)
    body += "<span role='doc-pagebreak' title='" + std::to_string(i) + "'/>one two three four five six ";
  body += "</p>";
  const auto parsed = parse(body, 96, 64);
  auto found = labels(parsed);
  ASSERT_EQ(found.size(), 80U);
  for (size_t i = 0; i < found.size(); ++i) EXPECT_EQ(found[i], std::to_string(i + 1));
  for (const auto& page : parsed.pages) {
    EXPECT_LE(page->publisherPageMarkerCount, Page::MAX_PUBLISHER_PAGE_MARKERS);
    for (uint8_t i = 0; i < page->publisherPageMarkerCount; ++i) EXPECT_GE(page->publisherPageMarkers[i].y, 0);
  }
}

TEST_F(PublisherPages, MarkerMovesWithAnOrphanLine) {
  const auto parsed = parse(
      "<p style='margin:0'>one<br/>two<br/>three</p>"
      "<p style='margin:0'><span role='doc-pagebreak' title='21'/>"
      "one two three four five six seven eight nine ten eleven twelve</p>",
      96, 64);
  ASSERT_GE(parsed.pages.size(), 2U);
  EXPECT_EQ(parsed.pages[0]->publisherPageMarkerCount, 0);
  ASSERT_EQ(parsed.pages[1]->publisherPageMarkerCount, 1);
  EXPECT_STREQ(parsed.pages[1]->publisherPageMarkers[0].label, "21");
  EXPECT_EQ(parsed.pages[1]->publisherPageMarkers[0].y, 0);
}

TEST_F(PublisherPages, LabelTruncationPreservesCompleteUtf8Characters) {
  const auto parsed = parse("<p><span role='doc-pagebreak' title='第十二頁第十二頁'/>text</p>");
  ASSERT_EQ(labels(parsed).size(), 1U);
  EXPECT_EQ(labels(parsed)[0], "第十二頁第");
}

TEST_F(PublisherPages, PageRoundTripAndRejectsTruncatedOrExcessMarkerRecords) {
  const std::string path = filePath();
  Page original;
  for (int i = 0; i < 9; ++i) original.addPublisherPageMarker(std::to_string(i).c_str(), i * 12);
  EXPECT_EQ(original.publisherPageMarkerCount, 8);
  {
    HalFile output;
    ASSERT_TRUE(output.open(path.c_str(), "wb"));
    ASSERT_TRUE(original.serialize(output));
  }
  {
    HalFile input;
    ASSERT_TRUE(input.open(path.c_str(), "rb"));
    auto cached = Page::deserialize(input);
    ASSERT_NE(cached, nullptr);
    ASSERT_EQ(cached->publisherPageMarkerCount, 8);
    EXPECT_STREQ(cached->publisherPageMarkers[7].label, "7");
    EXPECT_EQ(cached->publisherPageMarkers[7].y, 84);
  }
  {
    std::fstream bytes(path, std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(bytes.seekp(-1, std::ios::end));
    bytes.put('x');
  }
  {
    HalFile input;
    ASSERT_TRUE(input.open(path.c_str(), "rb"));
    EXPECT_EQ(Page::deserialize(input), nullptr);
  }
  std::filesystem::resize_file(path, 8);
  HalFile truncated;
  ASSERT_TRUE(truncated.open(path.c_str(), "rb"));
  EXPECT_EQ(Page::deserialize(truncated), nullptr);
  truncated.close();
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  const char excess[] = {0, 0, 0, 0, 0, 0, 9};
  output.write(excess, sizeof(excess));
  output.close();
  HalFile input;
  ASSERT_TRUE(input.open(path.c_str(), "rb"));
  EXPECT_EQ(Page::deserialize(input), nullptr);
}

TEST_F(PublisherPages, DrawsBoundedMarginLabelsAndRotatesUnicode) {
  Page page;
  page.addPublisherPageMarker("123", 0);
  page.addPublisherPageMarker("頁二", 70);
  const int gutter = publisherPageGutter(renderer);
  const auto layout = makeReaderPageLayout(480, 800, 0, 0, 0, 0, 5, 5, 0, 0, gutter);
  EXPECT_GE(layout.left, gutter);
  drawPublisherPageMarkers(renderer, page, 10, 90, layout.left);
  ASSERT_EQ(renderer.textDraws.size(), 3U);
  ASSERT_EQ(renderer.rotatedTextDraws.size(), 1U);
  EXPECT_EQ(renderer.textDrawY.front(), 10);
  EXPECT_LE(renderer.rotatedTextDraws[0].y, 90);
  EXPECT_LT(renderer.rotatedTextDraws[0].x, layout.left);
  renderer.textDraws.clear();
  renderer.rotatedTextDraws.clear();
  drawPublisherPageMarkers(renderer, page, 10, 12, layout.left);
  EXPECT_TRUE(renderer.textDraws.empty());
  EXPECT_TRUE(renderer.rotatedTextDraws.empty());
}

TEST_F(PublisherPages, KeepsLabelsInsideAllOrientedReadingAreas) {
  Page page;
  page.addPublisherPageMarker("42", 30000);
  page.addPublisherPageMarker("頁一", 30000);
  constexpr int dimensions[][2] = {{480, 800}, {800, 480}, {480, 800}, {800, 480}};
  for (int orientation = 0; orientation < 4; ++orientation) {
    renderer.viewInsets = {orientation, 3, 4, orientation + 2};
    const int gutter = publisherPageGutter(renderer);
    const auto layout = makeReaderPageLayout(dimensions[orientation][0], dimensions[orientation][1],
                                             renderer.viewInsets[0], renderer.viewInsets[1], renderer.viewInsets[2],
                                             renderer.viewInsets[3], 5, 5, 30, 30, gutter);
    renderer.textDraws.clear();
    renderer.textDrawY.clear();
    renderer.rotatedTextDraws.clear();
    const int bottom = dimensions[orientation][1] - layout.bottom;
    drawPublisherPageMarkers(renderer, page, layout.top, bottom, layout.left);
    ASSERT_EQ(renderer.textDraws.size(), 2U);
    ASSERT_EQ(renderer.rotatedTextDraws.size(), 1U);
    for (size_t i = 0; i < renderer.textDraws.size(); ++i) {
      EXPECT_GE(renderer.textDraws[i].x, renderer.viewInsets[3]);
      EXPECT_LT(renderer.textDraws[i].x, layout.left);
      EXPECT_GE(renderer.textDrawY[i], layout.top);
      EXPECT_LE(renderer.textDrawY[i] + renderer.getLineHeight(0), bottom);
    }
    EXPECT_LE(renderer.rotatedTextDraws[0].y, bottom);
  }
}

TEST_F(PublisherPages, RuledTextRowsRespectViewportAndRenderPass) {
  auto parsed = parse("<p>One line.</p><p>Two lines.</p>", 240, 160);
  ASSERT_EQ(parsed.pages.size(), 1u);
  const auto& page = *parsed.pages.front();
  page.renderWithRuling(renderer, 0, 7, 5, 247, 165, 1.0f, 2);
  ASSERT_EQ(renderer.rulings.size(), 2u);
  const auto rows = renderer.rulings;
  EXPECT_GT(rows[1][2], rows[0][2]);
  renderer.rulings.clear();
  page.renderWithRuling(renderer, 0, 7, 5, 247, rows[1][2], 1.0f, 3);
  ASSERT_EQ(renderer.rulings.size(), 1u);
  EXPECT_EQ(renderer.rulings.front(), (std::array<int, 4>{7, 247, rows[0][2], 3}));
  renderer.rulings.clear();
  page.renderWithRuling(renderer, 0, 7, 5, 247, 165, 1.0f, 0);
  renderer.renderMode = GfxRenderer::GRAYSCALE_LSB;
  page.renderWithRuling(renderer, 0, 7, 5, 247, 165, 1.0f, 1);
  renderer.renderMode = GfxRenderer::BW;
  renderer.scanning = true;
  page.renderWithRuling(renderer, 0, 7, 5, 247, 165, 1.0f, 1);
  EXPECT_TRUE(renderer.rulings.empty());
}

TEST_F(PublisherPages, RuledLayoutMeasuresTextWithoutPaintingAndKeepsClearance) {
  auto parsed = parse("<p>Letters <sup>up</sup> <sub>down</sub></p>", 240, 160);
  ASSERT_EQ(parsed.pages.size(), 1u);
  const auto& element = parsed.pages.front()->elements.front();
  ASSERT_EQ(element->getTag(), TAG_PageLine);
  const auto* line = static_cast<const PageLine&>(*element).getBlock();
  const int requested = 12;
  const auto geometry = line->ruledLayout(renderer, 0, requested);
  EXPECT_GT(geometry.height, requested);
  EXPECT_TRUE(renderer.textDraws.empty());
  EXPECT_EQ(renderer.drawnLineCount, 0);
  line->render(renderer, 0, 0, geometry.offset);
  ASSERT_FALSE(renderer.textDraws.empty());
  for (size_t i = 0; i < renderer.textDraws.size(); ++i) {
    const auto& word = renderer.textDraws[i];
    const auto extent =
        renderer.getTextVerticalBounds(0, word.text.c_str(), word.style, BidiUtils::BidiBaseDir::AUTO, 0);
    EXPECT_GE(renderer.textDrawY[i] + extent.top, RuledLineLayout::clearance);
    EXPECT_LE(renderer.textDrawY[i] + extent.bottom, geometry.height - 1 - RuledLineLayout::clearance);
  }
}

TEST(RuledLineInk, DistinguishesUppercaseProseAndPunctuation) {
  using Case = RuledLineLayout::Ink::LetterCase;
  RuledLineLayout::Ink ink;
  ink.observeText("· 123 —");
  EXPECT_EQ(ink.letters, Case::NoLetters);
  ink.observeText("ŚВ");
  EXPECT_EQ(ink.letters, Case::Capitals);
  ink.observeText("Élan");
  EXPECT_EQ(ink.letters, Case::Prose);
  ink.observeText("A");
  EXPECT_EQ(ink.letters, Case::Prose);
}
