"""Exercise the checked page creation path used by publisher annotations."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "lib/Epub/Epub/parsers/ChapterHtmlSlimParser.cpp").read_text()
method = source[source.index("bool ChapterHtmlSlimParser::createPage()"):
                source.index("void ChapterHtmlSlimParser::completeCurrentPage()")]
method += source[source.index("void ChapterHtmlSlimParser::requestStop()"):source.index("bool ChapterHtmlSlimParser::finishParse()")]
assert "new Page(" not in source
assert "new (std::nothrow) Page(" not in source
assert source.count("makeUniqueNoThrow<Page>()") == 2  # Current page and carried-line destination.
code = r'''
#include <cassert>
#include <memory>
#define LOG_ERR(...) ((void)0)
bool failAllocation = false;
struct Page {};
template<class T> std::unique_ptr<T> makeUniqueNoThrow() {
  return failAllocation ? nullptr : std::make_unique<T>();
}
enum class EpubBuildFailure { None, Cancelled, OutOfMemory };
constexpr bool XML_FALSE = false;
void XML_StopParser(void*, bool) {}
struct ChapterHtmlSlimParser {
  EpubBuildFailure parseFailure = EpubBuildFailure::None;
  void* xmlParser_ = nullptr;
  std::unique_ptr<Page> currentPage;
  bool layoutOom = false, stopRequested = false, currentPageVisibleOffsetSet = true;
  int currentPageNextY = 123;
  void requestStop();
  bool createPage();
};
''' + method + r'''
int main() {
  ChapterHtmlSlimParser parser;
  assert(parser.createPage());
  assert(parser.currentPage && parser.currentPageNextY == 0 && !parser.currentPageVisibleOffsetSet);
  assert(!parser.layoutOom && !parser.stopRequested);
  failAllocation = true;
  assert(!parser.createPage());
  assert(!parser.currentPage && parser.layoutOom && parser.stopRequested);
  assert(parser.parseFailure == EpubBuildFailure::OutOfMemory);
  ChapterHtmlSlimParser cancelled;
  cancelled.requestStop();
  assert(cancelled.parseFailure == EpubBuildFailure::Cancelled);
}
'''
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / "test.cpp").write_text(code)
    subprocess.run(["c++", "-std=c++20", str(path / "test.cpp"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("Page creation resets layout state and stops cleanly on allocation failure")
