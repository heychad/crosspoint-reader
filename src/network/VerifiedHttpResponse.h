#pragma once

#include <Logging.h>
#include <SecureHttpClient.h>
#include <TrustedTime.h>

#include <ctime>

namespace verifiedhttp {
inline bool clockReady() {
  if (!trustedtime::trustedNow()) trustedtime::syncNow(10000);
  const int64_t floor = trustedtime::trustedNow(), wall = std::time(nullptr);
  if (floor < 1735689600LL || wall < floor || wall > 4102444800LL) {
    LOG_ERR("HTTPS", "No valid certificate clock");
    return false;
  }
  return true;
}

inline bool validFraming(const freeink::SecureHttpClient& http, size_t limit) {
  const auto* encoding = http.getUniqueHeader("content-encoding");
  if (!encoding && !http.getHeader("content-encoding").empty()) return false;
  if (encoding && *encoding != "identity") return false;
  const auto* transfer = http.getUniqueHeader("transfer-encoding");
  if (!transfer && !http.getHeader("transfer-encoding").empty()) return false;
  if (transfer && *transfer != "chunked" && *transfer != "identity") return false;
  if (!http.hasContentLength()) return true;
  if (transfer) return false;
  const auto* length = http.getUniqueHeader("content-length");
  if (!length || length->empty()) return false;
  size_t parsed = 0;
  for (const unsigned char c : *length) {
    if (c < '0' || c > '9' || parsed > limit / 10) return false;
    parsed = parsed * 10 + c - '0';
    if (parsed > limit) return false;
  }
  return parsed == http.getContentLength();
}
}  // namespace verifiedhttp
