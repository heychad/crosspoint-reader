#pragma once
#include <HalStorage.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace epubtiming {
// Publish a new report only after reading back all bytes. Earlier reports may belong to an earlier boot.
template <size_t N>
bool writeReportFile(HalStorage& storage, const char* body, size_t length, uint32_t stamp, char (&savedPath)[N]) {
  if (!length) return false;
  auto write = [&]() {
    using Presence = HalStorage::PathStatus;
    const auto parent = storage.lookupPath("/zDev");
    if (parent == Presence::Failed || (parent == Presence::Missing && !storage.mkdir("/zDev", false))) return false;
    for (unsigned attempt = 0; attempt < 32; ++attempt, ++stamp) {
      char path[N], temporary[N];
      const int n = snprintf(path, N, "/zDev/timings-%lu.json", static_cast<unsigned long>(stamp));
      const int t = snprintf(temporary, N, "/zDev/timings-%lu.tmp", static_cast<unsigned long>(stamp));
      if (n < 0 || t < 0 || size_t(n) >= N || size_t(t) >= N) return false;
      const auto final = storage.lookupPath(path), staged = storage.lookupPath(temporary);
      if (final == Presence::Failed || staged == Presence::Failed) return false;
      if (final == Presence::Present || staged == Presence::Present) continue;
      auto file = storage.openChecked(temporary, O_CREAT | O_EXCL | O_WRONLY);
      if (!file || file.isDirectory() || file.write(reinterpret_cast<const uint8_t*>(body), length) != length ||
          !file.sync() || file.hasError() || !file.close())
        return false;
      file = storage.openChecked(temporary, O_RDONLY);
      if (!file || file.isDirectory() || file.fileSize64() != length) return false;
      char check[64];
      for (size_t offset = 0; offset < length;) {
        const size_t bytes = std::min(length - offset, sizeof(check));
        if (file.read(check, bytes) != int(bytes) || memcmp(check, body + offset, bytes)) return false;
        offset += bytes;
      }
      if (file.hasError() || !file.close() || !storage.observedSdmmcHealthy() ||
          storage.lookupPath(path) != Presence::Missing || !storage.rename(temporary, path) ||
          storage.lookupPath(temporary) != Presence::Missing || storage.lookupPath(path) != Presence::Present ||
          !storage.observedSdmmcHealthy())
        return false;
      memcpy(savedPath, path, size_t(n) + 1);
      return true;
    }
    return false;
  };
  return storage.withStorageLock([](void* context) { return (*static_cast<decltype(write)*>(context))(); }, &write);
}
}  // namespace epubtiming
