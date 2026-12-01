#include <Epub.h>
#include <SplitChapterPositions.h>
#include <Txt.h>
#include <esp_heap_caps.h>

#include <cassert>
#include <fstream>
#include <sstream>

bool Txt::isTxtOrMd(std::string_view path) { return path.ends_with(".txt"); }

using State = SplitChapterPositions::State;
constexpr char fixture[] = R"({"sourceSpineMap":{"version":1,"spineCount":2,"spine":[
{"index":0,"sourceSpineIndex":0,"containerDepth":1,"childRanges":[{"name":"p","offset":0,"count":4}]},
{"index":1,"sourceSpineIndex":0,"containerDepth":1,"childRanges":[{"name":"p","offset":4,"count":7}]},
{"index":2,"sourceSpineIndex":1}]}})";

static void roundTrip(const SplitChapterPositions& positions, std::string split, const std::string& original) {
  const auto initial = split;
  assert(positions.toOriginal(split) && split == original);
  assert(positions.toSplit(split) && split == initial);
}

int main(int argc, char** argv) {
  Epub book;
  SplitChapterPositions positions;
  if (argc == 3) {
    // The browser computes the expected local and original paths from real XML IDs.
    std::ifstream manifest(argv[1]), paths(argv[2]);
    assert(manifest && paths);
    book.manifest = std::string(std::istreambuf_iterator<char>(manifest), {});
    JsonDocument doc;
    assert(!deserializeJson(doc, book.manifest));
    book.hrefs.resize(doc["spine"].size());
    assert(positions.load(book) == State::Split);
    std::string line;
    size_t n = 0;
    while (std::getline(paths, line)) {
      const auto tab = line.find('\t');
      assert(tab != line.npos);
      roundTrip(positions, line.substr(0, tab), line.substr(tab + 1));
      ++n;
    }
    assert(n == 61);
    return 0;
  }
  book.manifest = fixture;
  assert(positions.load(book) == State::Split);
  roundTrip(positions, "/body/DocFragment[2]/body/section/p[2]/span/text()[2].17",
            "/body/DocFragment[1]/body/section/p[6]/span/text()[2].17");
  roundTrip(positions, "/body/DocFragment[3]/body/nav/a/text().1", "/body/DocFragment[2]/body/nav/a/text().1");
  std::string path = "/body/DocFragment[2]/body/section/p/text().0";
  assert(positions.toOriginal(path) && path == "/body/DocFragment[1]/body/section/p[5]/text().0");
  path = "/body/DocFragment[2]/body/section/p/text().0";
  assert(SplitChapterPositions::mapForFilename(book, false, path) == State::Unavailable);
  assert(path == "/body/DocFragment[2]/body/section/p/text().0");
  assert(SplitChapterPositions::mapForFilename(book, true, path) == State::Split);
  assert(path == "/body/DocFragment[1]/body/section/p[5]/text().0");
  path = "/body/DocFragment[1].0";
  assert(positions.toSplit(path) && path == "/body/DocFragment[1].0");
  for (std::string invalid : {"/body/DocFragment[2].0", "/body/DocFragment[2]/body/section/p[8]/text().0",
                              "/body/DocFragment[2]/body/section/p[99999999999999999999999]/text().0"}) {
    path = invalid;
    assert(!positions.toOriginal(path) && path == invalid);
  }
  for (const auto& [needle, replacement] :
       std::vector<std::pair<std::string, std::string>>{{"\"offset\":4", "\"offset\":3"},
                                                        {"\"offset\":4", "\"offset\":5"},
                                                        {"\"count\":7", "\"count\":65535"},
                                                        {"\"index\":1", "\"index\":0"},
                                                        {"\"sourceSpineIndex\":1", "\"sourceSpineIndex\":2"}}) {
    book.manifest = fixture;
    book.manifest.replace(book.manifest.find(needle), needle.size(), replacement);
    assert(positions.load(book) == State::Unavailable);
  }
  book.manifest = fixture;
  book.shortRead = true;
  assert(positions.load(book) == State::Unavailable);
  book.shortRead = false;
  psramAllocationsBeforeFailure = 1;
  assert(positions.load(book) == State::Unavailable);
  psramAllocationsBeforeFailure = SIZE_MAX;
  assert(positions.load(book) == State::Split);
  book.manifest.clear();
  assert(positions.load(book) == State::Unavailable);
  book.hrefs = {"Chapter.xhtml", "Notes.xhtml"};
  assert(positions.load(book) == State::Original);
  path = "any native path";
  assert(positions.toOriginal(path) && path == "any native path");
  book.manifest = R"({"version":1,"spine":[{"index":0},{"index":1}]})";
  assert(positions.load(book) == State::Original);
  book.manifest = R"({"chapterGroups":[{"index":0}]})";
  assert(positions.load(book) == State::Unavailable);
  book.manifest = std::string(65537, ' ');
  assert(positions.load(book) == State::Unavailable);
  book.path = "plain.txt";
  assert(positions.load(book) == State::Original);
}
