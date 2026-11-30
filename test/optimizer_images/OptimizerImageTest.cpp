#include <Epub.h>
#include <HalStorage.h>
#include <Txt.h>
#include <esp_heap_caps.h>

#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// PXC2 uses raw DEFLATE and supplies its own block and image CRCs.
extern "C" uint32_t uzlib_adler32(const void*, unsigned int, uint32_t) { std::abort(); }
extern "C" uint32_t uzlib_crc32(const void*, unsigned int, uint32_t) { std::abort(); }

bool Txt::isTxtOrMd(std::string_view path) { return path.ends_with(".txt") || path.ends_with(".md"); }

int main(int argc, char** argv) {
  assert(argc == 3 || argc == 4);
  std::ifstream input(argv[1], std::ios::binary);
  const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), {}};
  assert(!bytes.empty());
  Epub epub;
  HalFile book;
  assert(Storage.openFileForWrite("test", epub.filepath, book));
  assert(book.write(bytes.data(), bytes.size()) == bytes.size() && book.close());
  const char* destination = "/cache.pxc";
  if (argc == 4) {
    // Compare a released reference file including its little-endian dimensions.
    std::ifstream reference(argv[3], std::ios::binary);
    const std::vector<uint8_t> expected{std::istreambuf_iterator<char>(reference), {}};
    assert(expected.size() >= 4);
    epub.loadOptimizerImageIndex();
    assert(epub.seedOptimizerImageCache("OPS/cover.jpg", expected[0] | expected[1] << 8, expected[2] | expected[3] << 8,
                                        destination));
    HalFile result;
    assert(Storage.openFileForRead("test", destination, result) && result.size() == expected.size());
    std::vector<uint8_t> actual(expected.size());
    assert(result.read(actual.data(), actual.size()) == static_cast<int>(actual.size()) && actual == expected);
    return 0;
  }
  const auto seed = [&](int w = 65, const char* href = "OPS/cover.jpg") {
    return epub.seedOptimizerImageCache(href, w, 129, destination);
  };
  epub.decryptor = true;
  epub.loadOptimizerImageIndex();
  assert(!seed());
  epub.decryptor = false;
  epub.loadOptimizerImageIndex();
  assert(!seed(64) && !seed(65, "OPS/other.jpg"));
  if (std::string_view(argv[2]) == "fallback") {
    assert(!seed() && !Storage.exists(destination) && !Storage.exists("/cache.pxc.optimizer.tmp"));
    return 0;
  }
  if (epub.optimizerLegacyIndex) {
    // Fail each external-RAM allocation in turn, including JSON growth and
    // the final lookup table. No old index can survive a failed reload.
    bool recovered = false;
    for (size_t allowance = 0; allowance < 1024 && !recovered; ++allowance) {
      psramAllocationsBeforeFailure = allowance;
      epub.loadOptimizerImageIndex();
      recovered = epub.optimizerImageCount != 0;
      if (!recovered) assert(!epub.optimizerLegacyIndex && !seed() && !Storage.exists(destination));
    }
    psramAllocationsBeforeFailure = SIZE_MAX;
    assert(recovered && epub.optimizerLegacyIndex);
  }
  const std::string temporary = "/cache.pxc.optimizer.tmp";
  for (int fault = 0; fault < 4; ++fault) {
    if (fault == 0) Storage.failNextWriteFor(temporary, 17);
    if (fault == 1) Storage.failNextNewSyncFor(temporary);
    if (fault == 2) Storage.failNextNewCloseFor(temporary);
    if (fault == 3) Storage.failNextRenameFrom(temporary);
    assert(!seed() && !Storage.exists(destination) && !Storage.exists(temporary.c_str()));
  }
  assert(seed() && !seed());
  HalFile result;
  assert(Storage.openFileForRead("test", destination, result) && result.size() == 4 + 129 * 17);
  uint8_t dimensions[4];
  assert(result.read(dimensions, 4) == 4 && dimensions[0] == 65 && !dimensions[1] && dimensions[2] == 129 &&
         !dimensions[3]);
  for (int y = 0; y < 129; ++y) {
    uint8_t row[17];
    assert(result.read(row, sizeof(row)) == sizeof(row));
    for (int x = 0; x < 17; ++x) assert(row[x] == (x < 8 ? 0 : x < 16 ? 255 : 192));
  }
}
