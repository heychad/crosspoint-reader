#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Memory.h>
#include <Txt.h>
#include <ZipFile.h>

#include "LegacyOptimizerManifest.h"
#include "OptimizerIndex.h"
#include "PxcV2.h"

namespace {
constexpr char indexName[] = "META-INF/crossink/optimizer-images-v1.idx";
constexpr char manifestName[] = "META-INF/crossink/optimizer-v1.json";

struct IndexReader {
  HalFile& file;
  uint32_t start;
  uint32_t length;
  const uint8_t* memory;
  static bool read(void* context, uint32_t offset, uint8_t* data, size_t size) {
    auto& self = *static_cast<IndexReader*>(context);
    if (offset > self.length || size > self.length - offset) return false;
    if (self.memory) {
      memcpy(data, self.memory + offset, size);
      return true;
    }
    return self.file.seek(self.start + offset) && self.file.read(data, size) == static_cast<int>(size);
  }
};

bool copyRange(HalFile& book, const ZipFile::CheckedEntry& range, Print& sink) {
  uint8_t bytes[256];
  if (!book.seek(range.offset)) return false;
  for (size_t left = range.size; left;) {
    const auto n = std::min(left, sizeof(bytes));
    if (book.read(bytes, n) != static_cast<int>(n) || sink.write(bytes, n) != n) return false;
    left -= n;
  }
  return true;
}

// The caller has already checked the entry's method, size, and local header.
bool copyEntry(ZipFile& zip, HalFile& book, const char* name, const ZipFile::CheckedEntry& entry, Print& sink) {
  return entry.stored ? copyRange(book, entry, sink) : zip.readFileToStream(name, sink, 256);
}

struct ManifestSink final : Print {
  ManifestSink(uint8_t* bytes, size_t limit) : bytes(bytes), limit(limit) {}
  uint8_t* bytes;
  size_t limit, seen = 0;
  uint32_t crc = 0;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    if (size > limit - seen) return 0;
    if (bytes) memcpy(bytes + seen, data, size);
    crc = OptimizerFormat::crc(crc, data, size);
    seen += size;
    return size;
  }
};

struct Pxc1Sink final : Print {
  explicit Pxc1Sink(Print& out) : out(out) {}
  Print& out;
  uint8_t header[4] = {};
  size_t headerBytes = 0;
  uint32_t archiveCrc = 0, pixelCrc = 0;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    const size_t n = std::min(size, sizeof(header) - headerBytes);
    memcpy(header + headerBytes, data, n);
    headerBytes += n;
    pixelCrc = OptimizerFormat::crc(pixelCrc, data + n, size - n);
    archiveCrc = OptimizerFormat::crc(archiveCrc, data, size);
    return out.write(data, size);
  }
};

bool decodePixels(ZipFile& zip, HalFile& book, const ZipFile::CheckedEntry& entry,
                  const OptimizerFormat::Record& record, HalFile& output) {
  if (record.format == 1) {
    Pxc1Sink sink(output);
    return copyEntry(zip, book, record.pxcHref, entry, sink) && sink.headerBytes == sizeof(sink.header) &&
           OptimizerFormat::u16(sink.header) == record.width &&
           OptimizerFormat::u16(sink.header + 2) == record.height && sink.archiveCrc == entry.crc32 &&
           (!record.pixelCrc || sink.pixelCrc == record.pixelCrc);
  }
  if (!entry.stored) return false;
  auto workspace = makeUniqueNoThrow<PxcV2Workspace>();
  if (!workspace) return false;
  PxcV2 decoder(*workspace, output, record);
  return copyRange(book, entry, decoder) && decoder.finish();
}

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
  optimizerLegacyIndex.reset();
  if (decryptor || Txt::isTxtOrMd(filepath)) return;
  ZipFile zip(filepath);
  ZipFile::CheckedEntry manifest{}, index{};
  if (!zip.open() || !zip.getCheckedEntry(manifestName, manifest) || !manifest.size || manifest.size > 65536) return;
  size_t packagedSize = 0;
  const bool packaged = zip.getInflatedFileSize(indexName, &packagedSize);
  if (packaged &&
      (!zip.getCheckedEntry(indexName, index) || !index.stored || index.size < 32 || index.size > 32 + 208 * 256))
    return;

  HalFile book;
  if (!Storage.openFileForRead("PXC", filepath, book)) return;
  HalMemory::PsramBuffer legacy;
  if (!packaged) {
    legacy = HalMemory::allocatePsram(manifest.size);
    if (!legacy) return;
  }
  ManifestSink sink(legacy.get(), manifest.size);
  if (!copyEntry(zip, book, manifestName, manifest, sink) || sink.seen != manifest.size || sink.crc != manifest.crc32)
    return;
  if (!packaged) {
    legacy = OptimizerFormat::indexFromManifest(legacy.get(), manifest.size, manifest.crc32);
    if (!legacy) return;
    index.size = 32U + 208U * OptimizerFormat::u16(legacy.get() + 10);
  }
  auto scratch = makeUniqueNoThrow<OptimizerFormat::IndexScratch>();
  IndexReader reader{book, index.offset, index.size, legacy.get()};
  uint16_t count = 0;
  if (scratch &&
      OptimizerFormat::validateIndex(IndexReader::read, &reader, index.size, manifest.crc32, manifest.size, *scratch,
                                     count) &&
      book.close()) {
    optimizerIndexOffset = index.offset;
    optimizerImageCount = count;
    optimizerLegacyIndex = std::move(legacy);
  }
}

bool Epub::seedOptimizerImageCache(const char* href, int width, int height, const char* destination) const {
  if (!optimizerImageCount || !href || !destination || Storage.exists(destination)) return false;
  const auto normalized = FsHelpers::normalisePath(href);
  if (normalized.empty() || normalized.size() > 128) return false;
  HalFile book;
  if (!Storage.openFileForRead("PXC", filepath, book)) return false;
  IndexReader reader{book, optimizerIndexOffset, 32U + 208U * optimizerImageCount, optimizerLegacyIndex.get()};
  OptimizerFormat::Record record;
  if (!findRecord(reader, normalized, optimizerImageCount, record) || record.width != width || record.height != height)
    return false;
  ZipFile zip(filepath);
  ZipFile::CheckedEntry payload{};
  if (!zip.open() || !zip.getCheckedEntry(record.pxcHref, payload) || payload.size != record.bytes) return false;
  const std::string temporary = std::string(destination) + ".optimizer.tmp";
  HalFile output;
  if (!Storage.openFileForWrite("PXC", temporary, output)) return false;
  const bool valid = decodePixels(zip, book, payload, record, output) &&
                     output.size() == 4U + uint32_t((width + 3) / 4) * height && output.sync();
  const bool closed = output.close();
  if (valid && closed && Storage.rename(temporary.c_str(), destination)) return true;
  Storage.remove(temporary.c_str());
  return false;
}
