#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <vector>

#include "Epub/BookMetadataCache.h"
#include "ZipFile.h"

// Counting allocator: heap bytes allocated while `counting` is set and not yet freed.
namespace heap {
bool counting = false;
size_t live = 0;
size_t allocations = 0;

struct alignas(std::max_align_t) Header {
  size_t size;
  bool counted;
};

void* allocate(const size_t size) {
  auto* header = static_cast<Header*>(std::malloc(sizeof(Header) + size));
  if (!header) return nullptr;
  header->size = size;
  header->counted = counting;
  if (counting) {
    live += size;
    ++allocations;
  }
  return header + 1;
}

void release(void* p) {
  if (!p) return;
  auto* header = static_cast<Header*>(p) - 1;
  if (header->counted) live -= header->size;
  std::free(header);
}
}  // namespace heap

void* operator new(const size_t size) {
  void* p = heap::allocate(size);
  if (!p) throw std::bad_alloc();
  return p;
}
void* operator new[](const size_t size) { return operator new(size); }
void* operator new(const size_t size, const std::nothrow_t&) noexcept { return heap::allocate(size); }
void* operator new[](const size_t size, const std::nothrow_t&) noexcept { return heap::allocate(size); }
void operator delete(void* p) noexcept { heap::release(p); }
void operator delete[](void* p) noexcept { heap::release(p); }
void operator delete(void* p, size_t) noexcept { heap::release(p); }
void operator delete[](void* p, size_t) noexcept { heap::release(p); }

namespace {

std::string chapterHref(const int i) { return "OEBPS/Text/chapter" + std::to_string(i) + ".xhtml"; }
// Empty chapters, some across the window edge at item 32, give equal running totals.
uint32_t chapterBytes(const int i) {
  return (i % 37 == 5 || (i >= 30 && i < 35)) ? 0 : 1500 + static_cast<uint32_t>(i) * 7919 % 30000;
}

std::string cacheDir() {
  return testing::TempDir() + "book_metadata_cache_" + testing::UnitTest::GetInstance()->current_test_info()->name();
}

// Writes book.bin through the cache's own writer; returns every chapter's cumulative size.
std::vector<uint32_t> buildBook(const std::string& dir, const int spineCount, bool withToc = true,
                                const BookMetadataCache::BookMetadata& metadata = {}) {
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  zipEntrySizes.clear();
  std::vector<uint32_t> cumulative;
  for (int i = 0; i < spineCount; i++) {
    zipEntrySizes[chapterHref(i)] = chapterBytes(i);
    cumulative.push_back((i > 0 ? cumulative.back() : 0) + chapterBytes(i));
  }
  BookMetadataCache cache(dir);
  EXPECT_TRUE(cache.beginWrite() && cache.beginContentOpfPass());
  for (int i = 0; i < spineCount; i++) cache.createSpineEntry(chapterHref(i));
  EXPECT_TRUE(cache.endContentOpfPass() && cache.beginTocPass());
  if (withToc) {
    for (int i = 0; i < spineCount; i++) cache.createTocEntry("Chapter " + std::to_string(i), chapterHref(i), "", 1);
  }
  EXPECT_TRUE(cache.endTocPass() && cache.endWrite());
  EXPECT_TRUE(cache.buildBookBin("book.epub", metadata));
  EXPECT_TRUE(cache.cleanupTmpFiles());
  return cumulative;
}

}  // namespace

TEST(BookMetadataCacheTitles, BoundedSpineTitleReadsRealCache) {
  buildBook(cacheDir(), 10);
  BookMetadataCache cache(cacheDir());
  ASSERT_TRUE(cache.load());
  char title[32]{};
  ASSERT_TRUE(cache.copySpineTocTitle(4, title, sizeof(title)));
  EXPECT_STREQ(title, "Chapter 4");
  char shortTitle[5]{};
  ASSERT_TRUE(cache.copySpineTocTitle(4, shortTitle, sizeof(shortTitle)));
  EXPECT_STREQ(shortTitle, "Chap");
  EXPECT_FALSE(cache.copySpineTocTitle(10, title, sizeof(title)));
  EXPECT_EQ(title[0], '\0');
  std::filesystem::resize_file(cacheDir() + "/book.bin", 4);
  EXPECT_FALSE(cache.copySpineTocTitle(4, title, sizeof(title)));
  EXPECT_EQ(title[0], '\0');
}

// A loaded book must not hold heap per chapter: 5,000 chapters may hold at most 1 KB more than 30.
TEST(BookMetadataCacheHeap, ResidentHeapDoesNotGrowWithSpineCount) {
  size_t resident[2] = {};
  size_t loadAllocations[2] = {};
  for (const int spineCount : {30, 5000}) {
    const std::vector<uint32_t> cumulative = buildBook(cacheDir(), spineCount);
    BookMetadataCache cache(cacheDir());
    heap::live = 0;
    heap::allocations = 0;
    heap::counting = true;
    EXPECT_TRUE(cache.load());
    const size_t loaded = heap::live;
    loadAllocations[spineCount == 5000] = heap::allocations;
    for (int i = 0; i < spineCount; i++) EXPECT_EQ(cache.getCumulativeSize(i), cumulative[i]) << "spine " << i;
    EXPECT_EQ(heap::live, loaded) << spineCount << " chapters";
    heap::counting = false;
    resident[spineCount == 5000] = loaded;
  }
  EXPECT_LE(loadAllocations[1], loadAllocations[0] + 1) << "Loading chapter names would allocate per spine";
  EXPECT_LE(resident[1], resident[0] + 1024) << "30 chapters: " << resident[0] << " B";
}

TEST(BookMetadataCacheSizes, LastChapterAndWindowBoundariesMatchTheWriter) {
  for (int chapters : {1, 31, 32, 33, 64, 65}) {
    const auto cumulative = buildBook(cacheDir(), chapters);
    BookMetadataCache cache(cacheDir());
    ASSERT_TRUE(cache.load()) << chapters;
    for (int i = 0; i < chapters; ++i) EXPECT_EQ(cache.getCumulativeSize(i), cumulative[i]);
  }
}

TEST(BookMetadataCacheSizes, OpensExistingFormatWithoutContentsEntries) {
  const BookMetadataCache::BookMetadata metadata{"An omnibus", "An author", "en", "images/cover.jpg", "chapter1.xhtml"};
  const auto totals = buildBook(cacheDir(), 32, false, metadata);
  BookMetadataCache cache(cacheDir());
  ASSERT_TRUE(cache.load());
  EXPECT_EQ(cache.getTocCount(), 0);
  EXPECT_EQ(cache.coreMetadata.title, metadata.title);
  EXPECT_EQ(cache.coreMetadata.author, metadata.author);
  EXPECT_EQ(cache.coreMetadata.language, metadata.language);
  EXPECT_EQ(cache.coreMetadata.coverItemHref, metadata.coverItemHref);
  EXPECT_EQ(cache.coreMetadata.textReferenceHref, metadata.textReferenceHref);
  EXPECT_EQ(cache.getCumulativeSize(31), totals.back());
}

TEST(BookMetadataCacheSizes, FailedReloadDropsLoadedStateAndCanRetry) {
  const auto totals = buildBook(cacheDir(), 33);
  BookMetadataCache cache(cacheDir());
  ASSERT_TRUE(cache.load());
  const auto path = std::filesystem::path(cacheDir()) / "book.bin";
  std::ifstream input(path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  input.close();
  auto lastHref = bytes.find(chapterHref(32));
  ASSERT_NE(lastHref, std::string::npos);
  std::filesystem::resize_file(path, lastHref + chapterHref(32).size());
  EXPECT_FALSE(cache.load());
  EXPECT_FALSE(cache.isLoaded());
  EXPECT_EQ(cache.getCumulativeSize(32), 0u);
  {
    std::ofstream restored(path, std::ios::binary | std::ios::trunc);
    restored.write(bytes.data(), bytes.size());
  }
  ASSERT_TRUE(cache.load());
  EXPECT_EQ(cache.getCumulativeSize(32), totals.back());
}

// book.bin cut short inside a window: the window answers the total before it, never less.
TEST(BookMetadataCacheSizes, TruncatedWindowFallsBackToTheTotalBeforeIt) {
  const std::vector<uint32_t> cumulative = buildBook(cacheDir(), 100);
  const std::string path = cacheDir() + "/book.bin";
  std::ifstream in(path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const size_t href = bytes.find(chapterHref(64));
  ASSERT_NE(href, std::string::npos);
  BookMetadataCache cache(cacheDir());
  ASSERT_TRUE(cache.load());
  EXPECT_EQ(cache.getCumulativeSize(0), cumulative[0]);
  std::filesystem::resize_file(path, href + chapterHref(64).size());  // just before item 64's size
  EXPECT_EQ(cache.getCumulativeSize(63), cumulative[63]);
  EXPECT_EQ(cache.getCumulativeSize(64), cumulative[63]);
  // A lookup into that window tries the refill once and keeps the fallback; the next lookup retries.
  for (int attempt = 0; attempt < 2; attempt++) {
    const int opens = Storage.readOpens;
    EXPECT_EQ(cache.getSpineIndexForSize(cumulative[70]), 95);
    EXPECT_EQ(Storage.readOpens - opens, 1) << "attempt " << attempt;
  }
}

// The lookup answers what a scan of every item answers, for every boundary, and reads at most one window.
TEST(BookMetadataCacheSizes, SpineIndexForSizeMatchesLinearScan) {
  for (const int spineCount : {100, 5000}) {
    const std::vector<uint32_t> cumulative = buildBook(cacheDir(), spineCount);
    BookMetadataCache scanned(cacheDir());
    BookMetadataCache cache(cacheDir());
    ASSERT_TRUE(scanned.load() && cache.load());
    std::vector<uint32_t> totals;
    for (int i = 0; i < spineCount; i++) totals.push_back(scanned.getCumulativeSize(i));
    const uint32_t bookSize = cumulative.back();
    std::vector<uint32_t> targets = {0, bookSize - 1, bookSize, bookSize + 1, 0};
    for (const uint32_t total : cumulative) targets.insert(targets.end(), {total - 1, total, total + 1});
    for (const uint32_t size : targets) {
      int expected = -1;
      for (int i = 0; i < spineCount && expected < 0; i++) {
        if (totals[i] >= size) expected = i;
      }
      const int opens = Storage.readOpens;
      EXPECT_EQ(cache.getSpineIndexForSize(size), expected) << spineCount << " items, size " << size;
      EXPECT_LE(Storage.readOpens - opens, 1) << spineCount << " items, size " << size;
    }
  }
}

TEST(BookMetadataCacheToc, AdjacentLinksRetainTheirAnchorsAndSpineIndices) {
  const auto dir = cacheDir();
  std::filesystem::create_directories(dir);
  BookMetadataCache cache(dir);
  ASSERT_TRUE(cache.beginWrite() && cache.beginContentOpfPass());
  cache.createSpineEntry(chapterHref(0));
  cache.createSpineEntry(chapterHref(1));
  ASSERT_TRUE(cache.endContentOpfPass() && cache.beginTocPass());
  for (int i = 0; i < 20; ++i) cache.createTocEntry("Section", chapterHref(i == 19 ? 0 : 1), std::to_string(i), 1);
  ASSERT_TRUE(cache.endTocPass() && cache.endWrite());
  ASSERT_TRUE(cache.buildBookBin("book.epub", {}));
  ASSERT_TRUE(cache.load());
  for (int i = 0; i < 20; ++i) {
    const auto entry = cache.getTocEntry(i);
    EXPECT_EQ(entry.spineIndex, i == 19 ? 0 : 1);
    EXPECT_EQ(entry.anchor, std::to_string(i));
  }
  std::filesystem::remove_all(dir);
}

TEST(BookMetadataCacheToc, IncompleteSpineRecordFailsTheContentsPass) {
  const auto dir = cacheDir();
  std::filesystem::create_directories(dir);
  BookMetadataCache cache(dir);
  ASSERT_TRUE(cache.beginWrite() && cache.beginContentOpfPass());
  cache.createSpineEntry(chapterHref(0));
  ASSERT_TRUE(cache.endContentOpfPass());
  std::filesystem::resize_file(dir + "/spine.bin.tmp", 1);
  ASSERT_TRUE(cache.beginTocPass());
  cache.createTocEntry("Section", chapterHref(0), "", 1);
  EXPECT_FALSE(cache.endTocPass());
  std::filesystem::remove_all(dir);
}
TEST(TocSpineMemo, AdjacentAnchorsReuseOnlyTheExactSuccessfulSpineLookup) {
  TocSpineMemo memo;
  size_t searches = 0;
  const auto resolve = [&](const std::string_view href) {
    return memo.lookup(href, [&]() -> int16_t {
      ++searches;
      if (href == "OPS/a/ch.xhtml") return 3;
      if (href == "OPS/b/ch.xhtml") return 9;
      return -1;
    });
  };
  // The TOC parser retains the separate anchor in each output entry, but
  // these 18 adjacent entries all resolve the same unfragmented filename.
  for (int anchor = 0; anchor < 18; ++anchor) EXPECT_EQ(resolve("OPS/a/ch.xhtml"), 3);
  EXPECT_EQ(searches, 1U);

  EXPECT_EQ(resolve("OPS/z/ch.xhtml"), -1);
  EXPECT_EQ(resolve("OPS/z/ch.xhtml"), -1);
  EXPECT_EQ(resolve("OPS/a/ch.xhtml"), 3);
  EXPECT_EQ(resolve("OPS/b/ch.xhtml"), 9);
  EXPECT_EQ(resolve("OPS/b/ch.xhtml"), 9);
  EXPECT_EQ(resolve("OPS/a/ch.xhtml"), 3);
  EXPECT_EQ(searches, 6U);
}

TEST(TocSpineMemo, DoesNotTruncateUnknownPathsAndClearsBetweenPasses) {
  TocSpineMemo memo;
  const std::string prefix(64, 'p');
  const std::string longer = prefix + 'a';
  EXPECT_EQ(memo.lookup(prefix, [] { return 3; }), 3);
  EXPECT_EQ(memo.lookup(prefix, [] { return 8; }), 3);
  EXPECT_EQ(memo.lookup(longer, [] { return 9; }), 9);
  EXPECT_EQ(memo.lookup(longer, [] { return 10; }), 10);
  EXPECT_EQ(memo.lookup(prefix, [] { return 11; }), 11);
  memo.clear();
  EXPECT_EQ(memo.lookup(prefix, [] { return 12; }), 12);
}

TEST(BookMetadataCache, ColdBuildRequiresEveryMetadataOutputPathToBeFree) {
  const std::string dir = cacheDir();
  std::filesystem::create_directories(dir);
  ASSERT_TRUE(BookMetadataCache::buildPathsAbsent(dir));
  std::ofstream(dir + "/progress.bin") << "reading state";
  ASSERT_TRUE(BookMetadataCache::buildPathsAbsent(dir));
  for (const auto* name : {"book.bin", "spine.bin.tmp", "toc.bin.tmp"}) {
    const auto output = dir + "/" + name;
    ASSERT_TRUE(static_cast<bool>(std::ofstream(output) << "previous metadata"));
    EXPECT_FALSE(BookMetadataCache::buildPathsAbsent(dir)) << name;
    EXPECT_EQ(std::filesystem::file_size(output), 17u);
    ASSERT_TRUE(std::filesystem::remove(output));
  }
  EXPECT_TRUE(BookMetadataCache::buildPathsAbsent(dir));
  std::filesystem::remove_all(dir);
}
