#include "UiLanguageCatalog.h"

#include <CheckedStoragePath.h>
#include <HalStorage.h>
#ifndef SIMULATOR
#include <Arduino.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace uilanguagepacks {
using namespace language_cache;
namespace {
Result add(Catalog& catalog, const Metadata& metadata, const char* filename) {
  const size_t nameLength = std::strlen(metadata.name), codeLength = std::strlen(metadata.code);
  for (size_t i = 0; i < catalog.count; ++i) {
    auto& row = catalog.rows[i];
    if (!std::strcmp(metadata.code, catalog.text + row.code)) {
      row.duplicate = true;
      row.label = row.code;
      return Result::Ok;
    }
  }
  const size_t labelBytes = nameLength + codeLength + 4;
  const size_t required = labelBytes + codeLength + 1 + std::strlen(filename) + 1;
  if (catalog.count == Catalog::MAX_FILES || required > sizeof(catalog.text) - catalog.used) return Result::TooLarge;
  auto& row = catalog.rows[catalog.count++];
  row.label = static_cast<uint16_t>(catalog.used);
  std::snprintf(catalog.text + catalog.used, labelBytes, "%s (%s)", metadata.name, metadata.code);
  catalog.used += labelBytes;
  row.code = static_cast<uint16_t>(catalog.used);
  std::memcpy(catalog.text + catalog.used, metadata.code, codeLength + 1);
  catalog.used += codeLength + 1;
  row.filename = static_cast<uint16_t>(catalog.used);
  std::strcpy(catalog.text + catalog.used, filename);
  catalog.used += std::strlen(filename) + 1;
  row.duplicate = false;
  return Result::Ok;
}
}  // namespace

Result Catalog::discover() {
  count = used = 0;
  const auto status = Storage.lookupPath(DIRECTORY);
  if (status == HalStorage::PathStatus::Missing) return Result::Ok;
  if (status != HalStorage::PathStatus::Present) return Result::Io;
  auto dir = Storage.open(DIRECTORY);
  if (!dir || !dir.isDirectory()) return Result::Io;
  Inspector inspector;
  Result result = inspector.available() ? Result::Ok : Result::Memory;
  size_t files = 0;
  while (result == Result::Ok) {
#ifndef SIMULATOR
    // Leave time for other tasks between SD entries, even on a crowded card.
    delay(1);
#endif
    auto file = dir.openNextFile();
    if (!file) {
      if (dir.hasError()) result = Result::Io;
      break;
    }
    if (!file.isDirectory()) {
      char filename[255 * 3 + 1];
      const auto length = file.getName(filename, sizeof(filename));
      if (!length || length >= sizeof(filename) || file.hasError())
        result = Result::Io;
      else {
        const std::string_view name(filename, length);
        if (!isAppleDoubleFile(filename) && name.ends_with(".yaml") && validCheckedStorageComponent(name)) {
          if (++files > MAX_FILES)
            result = Result::TooLarge;
          else if (file.fileSize64() <= MAX_SOURCE_SIZE) {
            Metadata metadata;
            const auto inspected = inspector.inspect(
                {&file, [](void* ctx, void* out, size_t n) { return static_cast<HalFile*>(ctx)->read(out, n); }},
                metadata);
            if (inspected == Result::Ok)
              result = add(*this, metadata, filename);
            else if (inspected == Result::Io || inspected == Result::Memory)
              result = inspected;
          }
        }
      }
    }
    if (!file.close()) result = Result::Io;
  }
  if (!dir.close()) result = Result::Io;
  if (result != Result::Ok) {
    count = used = 0;
    return result;
  }
  std::sort(rows, rows + count,
            [this](const Row& a, const Row& b) { return std::strcmp(text + a.label, text + b.label) < 0; });
  for (size_t i = 0; i < count; ++i) labels[i] = text + rows[i].label;
  return Result::Ok;
}
}  // namespace uilanguagepacks
