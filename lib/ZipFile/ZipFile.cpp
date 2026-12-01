#include "ZipFile.h"

#include <BufferedFile.h>
#include <HalStorage.h>
#include <InflateStream.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>

struct ZipInflateCtx {
  HalFile* file = nullptr;
  size_t fileRemaining = 0;
  uint8_t* readBuf = nullptr;
  size_t readBufSize = 0;
};

namespace {
constexpr uint16_t ZIP_METHOD_STORED = 0;
constexpr uint16_t ZIP_METHOD_DEFLATED = 8;
// Central directory header excluding the filename, extra field, and comment.
constexpr size_t CENTRAL_HEADER_BYTES = 46;
constexpr size_t CENTRAL_READ_BUFFER_BYTES = 512;
constexpr uint32_t CENTRAL_HEADER_SIGNATURE = 0x02014b50;

uint16_t readLe16(const uint8_t* bytes) {
  uint16_t value;
  // memcpy to avoid unaligned access issues
  memcpy(&value, bytes, sizeof(value));
  return value;
}

uint32_t readLe32(const uint8_t* bytes) {
  uint32_t value;
  memcpy(&value, bytes, sizeof(value));
  return value;
}

ZipFile::FileStatSlim decodeStat(const uint8_t* header) {
  return {readLe16(header + 10), readLe16(header + 8),  readLe32(header + 16),
          readLe32(header + 20), readLe32(header + 24), readLe32(header + 42)};
}

// A visitor returns false once it has all its matches. Names longer than 255 bytes remain outside the lookup API.
template <typename Visit>
bool scanCentralDirectory(HalFile& file, const ZipFile::ZipDetails& details, Visit visit) {
  const size_t start = details.centralDirOffset;
  const size_t size = file.size();
  if (start > size || details.centralDirSize > size - start) return false;
  const size_t end = start + details.centralDirSize;
  serialization::BufferedFileReader directory(file, CENTRAL_READ_BUFFER_BYTES, CENTRAL_READ_BUFFER_BYTES);
  if (!directory.seek(start)) return false;
  uint8_t header[CENTRAL_HEADER_BYTES];
  char name[256];
  size_t entries = 0;
  while (directory.position() < end) {
    const size_t remaining = end - directory.position();
    const size_t count = std::min(remaining, sizeof(header));
    if (count < 4 || directory.read(header, count) != count) return false;
    if (readLe32(header) == 0x05054b50) {  // Optional digital signature at the end of the directory.
      if (count < 6 || size_t{6} + readLe16(header + 4) != remaining) return false;
      break;
    }
    if (count != sizeof(header) || readLe32(header) != CENTRAL_HEADER_SIGNATURE) return false;
    const size_t nameLength = readLe16(header + 28);
    const size_t tail = nameLength + readLe16(header + 30) + readLe16(header + 32);
    if (tail > remaining - sizeof(header)) return false;
    const size_t next = directory.position() + tail;
    ++entries;
    if (nameLength < sizeof(name)) {
      if (directory.read(name, nameLength) != nameLength) return false;
      name[nameLength] = '\0';
      if (!visit(std::string_view{name, nameLength}, decodeStat(header))) return true;
    }
    if (directory.position() != next && !directory.seek(next)) return false;
  }
  return entries == details.totalEntries || (details.totalEntries == UINT16_MAX && entries >= UINT16_MAX);
}

// RAII zip: opens the zip if not already open, closes on destruction only if
// it performed the open.  Removes the wasOpen/close boilerplate from every method.
class ScopedOpenClose final {
 public:
  [[nodiscard]] explicit ScopedOpenClose(ZipFile& zf) : zf(zf), needsClose(!zf.isOpen()) {
    if (needsClose) ok = zf.open();
  }
  ~ScopedOpenClose() {
    if (needsClose && ok) zf.close();
  }
  ScopedOpenClose(const ScopedOpenClose&) = delete;
  ScopedOpenClose& operator=(const ScopedOpenClose&) = delete;
  ScopedOpenClose(ScopedOpenClose&&) = delete;
  ScopedOpenClose& operator=(ScopedOpenClose&&) = delete;
  explicit operator bool() const { return ok || !needsClose; }

 private:
  ZipFile& zf;
  bool needsClose = false;
  bool ok = true;  // true when zip was already open (no open() call needed)
};

size_t zipFillCallback(void* vctx, const uint8_t** data) {
  auto* ctx = static_cast<ZipInflateCtx*>(vctx);
  if (ctx->fileRemaining == 0) return 0;

  const size_t toRead = ctx->fileRemaining < ctx->readBufSize ? ctx->fileRemaining : ctx->readBufSize;
  const int result = ctx->file->read(ctx->readBuf, toRead);
  // HalFile::read() returns a negative int on error. Treat it as end-of-stream
  // rather than letting the negative-to-size_t conversion underflow fileRemaining
  // and report a huge bytesRead, which would have the inflate library read past
  // the end of readBuf.
  if (result < 0) {
    LOG_ERR("ZIP", "Failed to read compressed data: %d", result);
    return 0;
  }
  const size_t bytesRead = static_cast<size_t>(result);
  ctx->fileRemaining -= bytesRead;

  *data = ctx->readBuf;
  return bytesRead;
}
}  // namespace

bool ZipFile::loadAllFileStatSlims() {
  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  if (!loadZipDetails()) return false;

  fileStatSlimCache.clear();
  fileStatSlimCache.reserve(zipDetails.totalEntries);
  if (!scanCentralDirectory(file, zipDetails, [this](std::string_view name, const FileStatSlim& stat) {
        fileStatSlimCache.emplace(name.data(), stat);
        return true;
      })) {
    fileStatSlimCache.clear();
    return false;
  }

  // Set cursor to start of central directory for sequential access
  lastCentralDirPos = zipDetails.centralDirOffset;
  lastCentralDirPosValid = true;

  return true;
}

bool ZipFile::enumerateFileEntriesImpl(void* context, void (*visit)(void*, std::string_view, const FileStatSlim&)) {
  const ScopedOpenClose zip{*this};
  return zip && loadZipDetails() &&
         scanCentralDirectory(file, zipDetails, [&](std::string_view name, const FileStatSlim& stat) {
           visit(context, name, stat);
           return true;
         });
}

bool ZipFile::loadFileStatSlim(const char* filename, FileStatSlim* fileStat) {
  if (!fileStatSlimCache.empty()) {
    const auto it = fileStatSlimCache.find(filename);
    if (it != fileStatSlimCache.end()) {
      *fileStat = it->second;
      return true;
    }
    return false;
  }

  if (lastLookupValid && lastLookupName == filename) {
    *fileStat = lastLookup;
    return true;
  }

  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  if (!loadZipDetails()) return false;

  // Start after the preceding match, then wrap at the end. The buffer makes
  // adjacent header reads and skips within the same window local to RAM.
  const uint32_t startPos = lastCentralDirPosValid ? lastCentralDirPos : zipDetails.centralDirOffset;
  uint32_t entryStart = startPos;
  bool wrapped = false;
  const size_t archiveSize = file.size();
  serialization::BufferedFileReader directory(file, CENTRAL_READ_BUFFER_BYTES, CENTRAL_READ_BUFFER_BYTES);

  const size_t targetLen = strlen(filename);
  uint8_t header[CENTRAL_HEADER_BYTES];
  char itemName[256];

  while (!wrapped || entryStart < startPos) {
    if (entryStart > archiveSize || !directory.seek(entryStart)) {
      LOG_ERR("ZIP", "Invalid central directory offset for %s", filename);
      return false;
    }
    const size_t available = archiveSize - entryStart;
    const size_t headerRead = directory.read(header, sizeof(header));
    if (headerRead != std::min(sizeof(header), available)) {
      LOG_ERR("ZIP", "Failed to read central directory for %s", filename);
      return false;
    }

    if (headerRead != sizeof(header) || readLe32(header) != CENTRAL_HEADER_SIGNATURE) {
      if (wrapped || startPos == zipDetails.centralDirOffset) break;
      entryStart = zipDetails.centralDirOffset;
      wrapped = true;
      continue;
    }

    const uint16_t nameLen = readLe16(header + 28);
    const uint16_t extraLen = readLe16(header + 30);
    const uint16_t commentLen = readLe16(header + 32);
    const size_t entryBytes = sizeof(header) + nameLen + extraLen + commentLen;
    if (entryBytes > available || entryBytes > UINT32_MAX - entryStart) {
      LOG_ERR("ZIP", "Invalid central directory entry length for %s", filename);
      return false;
    }
    const uint32_t nextEntry = entryStart + entryBytes;

    if (nameLen == targetLen && nameLen < sizeof(itemName)) {
      const size_t nameRead = directory.read(itemName, nameLen);
      if (nameRead != nameLen) {
        LOG_ERR("ZIP", "Failed to read entry name for %s", filename);
        return false;
      }
      if (memcmp(itemName, filename, nameLen) == 0) {
        *fileStat = decodeStat(header);
        lastCentralDirPos = nextEntry;
        lastCentralDirPosValid = true;
        lastLookupName.assign(filename, nameLen);
        lastLookup = *fileStat;
        lastLookupValid = true;
        return true;
      }
    }

    entryStart = nextEntry;
  }

  return false;
}

long ZipFile::getDataOffset(const FileStatSlim& fileStat) {
  const ScopedOpenClose zip{*this};
  if (!zip) return -1;

  constexpr auto localHeaderSize = 30;

  uint8_t pLocalHeader[localHeaderSize];
  const uint64_t fileOffset = fileStat.localHeaderOffset;

  if (!file.seek(fileOffset)) return -1;
  const size_t read = file.read(pLocalHeader, localHeaderSize);

  if (read != localHeaderSize) {
    LOG_ERR("ZIP", "Something went wrong reading the local header");
    return -1;
  }

  if (pLocalHeader[0] + (pLocalHeader[1] << 8) + (pLocalHeader[2] << 16) + (pLocalHeader[3] << 24) !=
      0x04034b50 /* ZIP local file header signature */) {
    LOG_ERR("ZIP", "Not a valid zip file header");
    return -1;
  }

  const uint16_t filenameLength = pLocalHeader[26] + (pLocalHeader[27] << 8);
  const uint16_t extraOffset = pLocalHeader[28] + (pLocalHeader[29] << 8);
  return fileOffset + localHeaderSize + filenameLength + extraOffset;
}

bool ZipFile::loadZipDetails() {
  if (zipDetails.isSet) {
    return true;
  }

  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  const size_t fileSize = file.size();
  if (fileSize < 22) {
    LOG_ERR("ZIP", "File too small to be a valid zip");
    return false;  // Minimum EOCD size is 22 bytes
  }

  // We scan the last 1KB (or the whole file if smaller) for the EOCD signature
  // 0x06054b50 is stored as 0x50, 0x4b, 0x05, 0x06 in little-endian
  const int scanRange = fileSize > 1024 ? 1024 : fileSize;
  const auto buffer = makeUniqueNoThrow<uint8_t[]>(scanRange);
  if (!buffer) {
    LOG_ERR("ZIP", "Failed to allocate memory for EOCD scan buffer");
    return false;
  }

  if (!file.seek(fileSize - scanRange) || file.read(buffer.get(), scanRange) != scanRange) {
    LOG_ERR("ZIP", "Could not read end of central directory");
    return false;
  }

  // Scan backwards for the signature
  int foundOffset = -1;
  for (int i = scanRange - 22; i >= 0; i--) {
    constexpr uint32_t signature = 0x06054b50;
    if (readLe32(buffer.get() + i) == signature) {
      foundOffset = i;
      break;
    }
  }

  if (foundOffset == -1) {
    LOG_ERR("ZIP", "EOCD signature not found in zip file");
    return false;
  }

  // Now extract the values we need from the EOCD record
  // Relative positions within EOCD:
  // Offset 10: Total number of entries (2 bytes)
  // Offset 16: Offset of start of central directory with respect to the starting disk number (4 bytes)
  zipDetails.totalEntries = readLe16(buffer.get() + foundOffset + 10);
  zipDetails.centralDirSize = readLe32(buffer.get() + foundOffset + 12);
  zipDetails.centralDirOffset = readLe32(buffer.get() + foundOffset + 16);
  zipDetails.isSet = true;

  return true;
}

bool ZipFile::open() {
  if (!Storage.openFileForRead("ZIP", filePath, file)) {
    return false;
  }
  return true;
}

bool ZipFile::close() {
  if (file) {
    // Explicit close() required: member variable persists beyond function scope
    file.close();
  }
  lastCentralDirPos = 0;
  lastCentralDirPosValid = false;
  // the archive may change before the next open
  lastLookupValid = false;
  return true;
}

bool ZipFile::getInflatedFileSize(const char* filename, size_t* size) {
  FileStatSlim fileStat = {};
  if (!loadFileStatSlim(filename, &fileStat)) {
    return false;
  }

  *size = static_cast<size_t>(fileStat.uncompressedSize);
  return true;
}

bool ZipFile::getCheckedEntry(const char* filename, CheckedEntry& entry) {
  const ScopedOpenClose archive{*this};
  FileStatSlim stat{};
  if (!archive || !loadFileStatSlim(filename, &stat) || (stat.flags & 1) ||
      (stat.method != ZIP_METHOD_STORED && stat.method != ZIP_METHOD_DEFLATED) ||
      (stat.method == ZIP_METHOD_STORED && stat.compressedSize != stat.uncompressedSize) ||
      !file.seek(stat.localHeaderOffset))
    return false;
  uint8_t header[30];
  if (file.read(header, sizeof(header)) != sizeof(header) || readLe32(header) != 0x04034b50 ||
      readLe16(header + 6) != stat.flags || readLe16(header + 8) != stat.method)
    return false;
  const size_t nameLength = strlen(filename);
  char name[256];
  if (nameLength >= sizeof(name) || readLe16(header + 26) != nameLength ||
      file.read(name, nameLength) != static_cast<int>(nameLength) || memcmp(name, filename, nameLength))
    return false;
  const uint64_t offset = uint64_t(stat.localHeaderOffset) + sizeof(header) + nameLength + readLe16(header + 28);
  if (offset + stat.compressedSize > zipDetails.centralDirOffset || offset + stat.compressedSize > file.size())
    return false;
  entry = {static_cast<uint32_t>(offset), stat.uncompressedSize, stat.crc32, stat.method == ZIP_METHOD_STORED};
  return true;
}

int ZipFile::fillUncompressedSizes(std::deque<SizeTarget>& targets, std::deque<uint32_t>& sizes) {
  if (targets.empty()) {
    return 0;
  }

  const ScopedOpenClose zip{*this};
  if (!zip) return 0;

  if (!loadZipDetails()) return 0;

  int matched = 0;
  scanCentralDirectory(file, zipDetails, [&](std::string_view name, const FileStatSlim& stat) {
    const SizeTarget key{fnvHash64(name.data(), name.size()), static_cast<uint16_t>(name.size()), 0};
    auto it = std::lower_bound(targets.begin(), targets.end(), key, [](const SizeTarget& a, const SizeTarget& b) {
      return a.hash < b.hash || (a.hash == b.hash && a.len < b.len);
    });
    while (it != targets.end() && it->hash == key.hash && it->len == key.len) {
      if (it->index < sizes.size()) {
        sizes[it->index] = stat.uncompressedSize;
        ++matched;
      }
      ++it;
    }
    return static_cast<size_t>(matched) < targets.size();
  });
  // Unmatched sizes keep the caller's fallback to individual ZIP lookups.
  return matched;
}

uint8_t* ZipFile::readFileToMemory(const char* filename, size_t* size, const bool trailingNullByte) {
  const ScopedOpenClose zip{*this};
  if (!zip) return nullptr;

  FileStatSlim fileStat = {};
  if (!loadFileStatSlim(filename, &fileStat)) return nullptr;

  const long fileOffset = getDataOffset(fileStat);
  if (fileOffset < 0) return nullptr;

  file.seek(fileOffset);

  const auto deflatedDataSize = fileStat.compressedSize;
  const auto inflatedDataSize = fileStat.uncompressedSize;
  const auto dataSize = trailingNullByte ? inflatedDataSize + 1 : inflatedDataSize;
  const auto data = static_cast<uint8_t*>(malloc(dataSize));
  if (data == nullptr) {
    LOG_ERR("ZIP", "Failed to allocate memory for output buffer (%zu bytes)", dataSize);
    return nullptr;
  }

  if (fileStat.method == ZIP_METHOD_STORED) {
    // no deflation, just read content
    const size_t dataRead = file.read(data, inflatedDataSize);

    if (dataRead != inflatedDataSize) {
      LOG_ERR("ZIP", "Failed to read data");
      free(data);
      return nullptr;
    }

    // Continue out of block with data set
  } else if (fileStat.method == ZIP_METHOD_DEFLATED) {
    auto* fileReadBuffer = static_cast<uint8_t*>(malloc(1024));
    if (!fileReadBuffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for zip file read buffer");
      free(data);
      return nullptr;
    }

    ZipInflateCtx ctx;
    ctx.file = &file;
    ctx.fileRemaining = deflatedDataSize;
    ctx.readBuf = fileReadBuffer;
    ctx.readBufSize = 1024;

    // One-shot mode: `data` holds the entire output, so back-references
    // resolve inside it and no 32KB window is allocated.
    InflateStream inflate;
    if (!inflate.init(false)) {
      LOG_ERR("ZIP", "Failed to init inflate stream for %s", filename);
      free(fileReadBuffer);
      free(data);
      return nullptr;
    }
    inflate.setFill(zipFillCallback, &ctx);

    if (!inflate.read(data, inflatedDataSize)) {
      LOG_ERR("ZIP", "Failed to inflate file");
      free(fileReadBuffer);
      free(data);
      return nullptr;
    }
    free(fileReadBuffer);

    // Continue out of block with data set
  } else {
    LOG_ERR("ZIP", "Unsupported compression method");
    free(data);
    return nullptr;
  }

  if (trailingNullByte) data[inflatedDataSize] = '\0';
  if (size) *size = inflatedDataSize;
  return data;
}

bool ZipFile::readFileToStream(const char* filename, Print& out, const size_t chunkSize, const bool allowEarlyStop) {
  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  FileStatSlim fileStat = {};
  if (!loadFileStatSlim(filename, &fileStat)) return false;

  const long fileOffset = getDataOffset(fileStat);
  if (fileOffset < 0) return false;

  if (!file.seek(fileOffset)) return false;
  const auto deflatedDataSize = fileStat.compressedSize;
  const auto inflatedDataSize = fileStat.uncompressedSize;

  if (fileStat.method == ZIP_METHOD_STORED) {
    // no deflation, just read content
    const auto buffer = static_cast<uint8_t*>(malloc(chunkSize));
    if (!buffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for buffer");
      return false;
    }

    size_t remaining = inflatedDataSize;
    while (remaining > 0) {
      const size_t requested = std::min(remaining, chunkSize);
      const auto dataRead = file.read(buffer, requested);
      if (dataRead <= 0 || static_cast<size_t>(dataRead) > requested) {
        LOG_ERR("ZIP", "Could not read more bytes");
        free(buffer);
        return false;
      }

      if (out.write(buffer, dataRead) != static_cast<size_t>(dataRead)) {
        free(buffer);
        if (allowEarlyStop) return true;  // sink has what it needs
        LOG_ERR("ZIP", "Failed to write all output bytes to stream");
        return false;
      }
      remaining -= dataRead;
    }

    free(buffer);
    return true;
  }

  if (fileStat.method == ZIP_METHOD_DEFLATED) {
    auto* fileReadBuffer = static_cast<uint8_t*>(malloc(chunkSize));
    if (!fileReadBuffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for zip file read buffer");
      return false;
    }

    auto* outputBuffer = static_cast<uint8_t*>(malloc(chunkSize));
    if (!outputBuffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for output buffer");
      free(fileReadBuffer);
      return false;
    }

    ZipInflateCtx ctx;
    ctx.file = &file;
    ctx.fileRemaining = deflatedDataSize;
    ctx.readBuf = fileReadBuffer;
    ctx.readBufSize = chunkSize;

    InflateStream inflate;
    if (!inflate.init(true)) {
      LOG_ERR("ZIP", "Failed to init inflate stream for %s", filename);
      free(outputBuffer);
      free(fileReadBuffer);
      return false;
    }
    inflate.setFill(zipFillCallback, &ctx);

    bool success = false;
    size_t totalProduced = 0;

    while (true) {
      size_t produced;
      const InflateStream::Status status = inflate.readAtMost(outputBuffer, chunkSize, &produced);

      totalProduced += produced;
      if (totalProduced > static_cast<size_t>(inflatedDataSize)) {
        LOG_ERR("ZIP", "Decompressed size exceeds expected (%zu > %zu)", totalProduced,
                static_cast<size_t>(inflatedDataSize));
        break;
      }

      if (produced > 0) {
        if (out.write(outputBuffer, produced) != produced) {
          if (allowEarlyStop) {
            success = true;  // sink has what it needs
          } else {
            LOG_ERR("ZIP", "Failed to write all output bytes to stream");
          }
          break;
        }
      }

      if (status == InflateStream::Status::Done) {
        if (totalProduced != static_cast<size_t>(inflatedDataSize)) {
          LOG_ERR("ZIP", "Decompressed size mismatch (expected %zu, got %zu)", static_cast<size_t>(inflatedDataSize),
                  totalProduced);
          break;
        }
        LOG_DBG("ZIP", "Decompressed %d bytes into %d bytes", deflatedDataSize, inflatedDataSize);
        success = true;
        break;
      }

      if (status == InflateStream::Status::Error) {
        LOG_ERR("ZIP", "Decompression failed");
        break;
      }
      // InflateStream::Status::Ok: output buffer full, continue
    }

    free(outputBuffer);
    free(fileReadBuffer);
    return success;  // inflate destructor frees the decompressor state + window
  }

  LOG_ERR("ZIP", "Unsupported compression method");
  return false;
}
