#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Memory.h>
#include <Txt.h>
#include <ZipFile.h>

#include "OptimizerIndex.h"
#include "PxcV2.h"

namespace {
constexpr char indexName[] = "META-INF/crossink/optimizer-images-v1.idx";
constexpr char manifestName[] = "META-INF/crossink/optimizer-v1.json";

struct IndexReader {
  HalFile& file;
  ZipFile::StoredRange range;
  static bool read(void* context, uint32_t offset, uint8_t* data, size_t size) {
    auto& self = *static_cast<IndexReader*>(context);
    return offset <= self.range.size && size <= self.range.size - offset &&
           self.file.seek(self.range.offset + offset) && self.file.read(data, size) == static_cast<int>(size);
  }
};

bool copyRange(HalFile& book, const ZipFile::StoredRange& range, Print& sink) {
  uint8_t bytes[256];
  if (!book.seek(range.offset)) return false;
  for (size_t left = range.size; left;) {
    const auto n = std::min(left, sizeof(bytes));
    if (book.read(bytes, n) != static_cast<int>(n) || sink.write(bytes, n) != n) return false;
    left -= n;
  }
  return true;
}

struct ManifestCrc final : Print {
  uint32_t crc = 0;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    crc = OptimizerFormat::crc(crc, data, size);
    return size;
  }
};

bool findRecord(IndexReader& reader, const std::string& href, uint16_t count, OptimizerFormat::Record& record) {
  uint8_t bytes[208];
  for (uint16_t i = 0; i < count; ++i) {
    if (!IndexReader::read(&reader, 32U + sizeof(bytes) * i, bytes, sizeof(bytes))) return false;
    if (!memcmp(bytes, href.c_str(), href.size() + 1)) return OptimizerFormat::decodeRecord(bytes, record);
  }
  return false;
}
}  // namespace

void Epub::loadOptimizerImageIndex() {
  optimizerImageCount = 0;
  if (decryptor || Txt::isTxtOrMd(filepath)) return;
  ZipFile zip(filepath);
  ZipFile::StoredRange index{}, manifest{};
  if (!zip.open() || !zip.getStoredFileRange(indexName, index) || index.size < 32 || index.size > 32 + 208 * 256 ||
      !zip.getStoredFileRange(manifestName, manifest) || !manifest.size || manifest.size > 65536)
    return;
  zip.close();
  HalFile book;
  ManifestCrc identity;
  if (!Storage.openFileForRead("PXC", filepath, book) || !copyRange(book, manifest, identity)) return;
  auto scratch = makeUniqueNoThrow<OptimizerFormat::IndexScratch>();
  IndexReader reader{book, index};
  uint16_t count = 0;
  if (scratch &&
      OptimizerFormat::validateIndex(IndexReader::read, &reader, index.size, identity.crc, manifest.size, *scratch,
                                     count) &&
      book.close()) {
    optimizerIndexOffset = index.offset;
    optimizerImageCount = count;
  }
}

bool Epub::seedOptimizerImageCache(const char* href, int width, int height, const char* destination) const {
  if (!optimizerImageCount || !href || !destination || Storage.exists(destination)) return false;
  const auto normalized = FsHelpers::normalisePath(href);
  if (normalized.empty() || normalized.size() > 128) return false;
  HalFile book;
  if (!Storage.openFileForRead("PXC", filepath, book)) return false;
  IndexReader reader{book, {optimizerIndexOffset, 32U + 208U * optimizerImageCount}};
  OptimizerFormat::Record record;
  if (!findRecord(reader, normalized, optimizerImageCount, record) || record.format != 2 || record.width != width ||
      record.height != height)
    return false;
  ZipFile::StoredRange payload{};
  if (!ZipFile(filepath).getStoredFileRange(record.pxcHref, payload) || payload.size != record.bytes) return false;

  auto workspace = makeUniqueNoThrow<PxcV2Workspace>();
  if (!workspace) return false;
  const std::string temporary = std::string(destination) + ".optimizer.tmp";
  HalFile output;
  if (!Storage.openFileForWrite("PXC", temporary, output)) return false;
  PxcV2 decoder(*workspace, output, record);
  const bool valid = copyRange(book, payload, decoder) && decoder.finish() &&
                     output.size() == 4U + uint32_t((width + 3) / 4) * height && output.sync();
  const bool closed = output.close();
  if (valid && closed && Storage.rename(temporary.c_str(), destination)) return true;
  Storage.remove(temporary.c_str());
  return false;
}
