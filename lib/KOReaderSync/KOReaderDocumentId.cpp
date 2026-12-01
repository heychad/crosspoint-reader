#include "KOReaderDocumentId.h"

#include <HalStorage.h>
#include <Logging.h>
#include <MD5Builder.h>

#include <algorithm>

namespace {
// Extract filename from path (everything after last '/')
std::string getFilename(const std::string& path) {
  const size_t pos = path.rfind('/');
  if (pos == std::string::npos) {
    return path;
  }
  return path.substr(pos + 1);
}
}  // namespace

std::string KOReaderDocumentId::calculateFromFilename(const std::string& filePath) {
  const std::string filename = getFilename(filePath);
  if (filename.empty()) {
    return "";
  }

  MD5Builder md5;
  md5.begin();
  md5.add(filename.c_str());
  md5.calculate();

  std::string result = md5.toString().c_str();
  LOG_DBG("KODoc", "Filename hash: %s (from '%s')", result.c_str(), filename.c_str());
  return result;
}

size_t KOReaderDocumentId::getOffset(int i) {
  // Offset = 1024 << (2*i)
  // For i = -1: KOReader uses a value of 0
  // For i >= 0: 1024 << (2*i)
  if (i < 0) {
    return 0;
  }
  return CHUNK_SIZE << (2 * i);
}

std::string KOReaderDocumentId::calculate(const std::string& filePath) {
  auto file = Storage.openChecked(filePath.c_str(), O_RDONLY);
  if (!file || file.isDirectory()) return {};
  const auto fileSize = file.fileSize64();
  if (file.hasError()) return {};

  MD5Builder md5;
  md5.begin();
  uint8_t buffer[CHUNK_SIZE];
  for (int i = -1; i < OFFSET_COUNT - 1; ++i) {
    const auto offset = getOffset(i);
    if (offset >= fileSize) break;
    const auto length = static_cast<size_t>(std::min<uint64_t>(sizeof(buffer), fileSize - offset));
    if (!file.seekSet(offset) || file.read(buffer, length) != static_cast<int>(length) || file.hasError()) {
      LOG_ERR("KODoc", "Cannot read document ID sample at %zu", offset);
      return {};
    }
    md5.add(buffer, length);
  }
  const bool complete = file.fileSize64() == fileSize && !file.hasError();
  if (!file.close() || !complete) return {};
  md5.calculate();
  return md5.toString().c_str();
}
