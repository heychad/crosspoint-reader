#pragma once

#include <BoundedJsonAllocator.h>
#include <HalMemory.h>

#include "OptimizerFormat.h"

namespace OptimizerFormat {
struct JsonPsram {
  static void* allocate(size_t size) { return HalMemory::allocatePsram(size).release(); }
  static void release(void* ptr) { HalMemory::PsramDeleter{}(static_cast<uint8_t*>(ptr)); }
};

// Convert a JSON-only package once per book. The binary index is released
// when the book closes. Its bounded size fits the X4 Pro's external RAM.
inline HalMemory::PsramBuffer indexFromManifest(const uint8_t* json, size_t length, uint32_t manifestCrc) {
  serialization::BoundedJsonAllocator<128 * 1024, JsonPsram> allocator;
  JsonDocument filter(&allocator);
  filter["format"] = true;
  filter["version"] = true;
  auto image = filter["images"].to<JsonArray>().add<JsonObject>();
  for (const char* key : {"href", "pxc", "width", "height", "pxcFormat", "pxcBytes", "pixelCrc32"}) image[key] = true;
  if (filter.overflowed()) return {};
  JsonDocument doc(&allocator);
  if (deserializeJson(doc, json, length, DeserializationOption::Filter(filter)) ||
      strcmp(doc["format"] | "", "crossink-optimizer") || !doc["version"].is<unsigned>() || doc["version"] != 1)
    return {};
  const JsonArrayConst images = doc["images"];
  if (images.isNull() || images.size() == 0 || images.size() > 256) return {};
  auto index = HalMemory::allocatePsram(32 + images.size() * 208);
  if (!index) return {};
  size_t written = 32;
  for (JsonObjectConst entry : images) {
    Record record{};
    const JsonString href = entry["href"].as<JsonString>(), pxc = entry["pxc"].as<JsonString>();
    if (href.isNull() || href.size() >= sizeof(record.href) || memchr(href.c_str(), 0, href.size()) || pxc.isNull() ||
        pxc.size() >= sizeof(record.pxcHref) || memchr(pxc.c_str(), 0, pxc.size()) || !entry["width"].is<uint16_t>() ||
        !entry["height"].is<uint16_t>())
      return {};
    memcpy(record.href, href.c_str(), href.size());
    memcpy(record.pxcHref, pxc.c_str(), pxc.size());
    record.width = entry["width"];
    record.height = entry["height"];
    if ((!entry["pxcFormat"].isNull() && !entry["pxcFormat"].is<const char*>()) ||
        (!entry["pixelCrc32"].isNull() && !entry["pixelCrc32"].is<uint32_t>()))
      return {};
    const JsonString formatValue = entry["pxcFormat"].as<JsonString>();
    if (!formatValue.isNull() && strlen(formatValue.c_str()) != formatValue.size()) return {};
    const char* format = formatValue.isNull() ? "pxc1" : formatValue.c_str();
    if (!strcmp(format, "pxc1")) {
      record.format = 1;
      record.bytes = 4U + uint32_t((record.width + 3) / 4) * record.height;
    } else if (!strcmp(format, "pxc2") && entry["pxcBytes"].is<uint32_t>()) {
      record.format = 2;
      record.bytes = entry["pxcBytes"];
    } else
      return {};
    record.pixelCrc = entry["pixelCrc32"] | 0U;
    if (!valid(record)) return {};
    encodeRecord(record, index.get() + written);
    written += 208;
  }
  indexHeader(index.get(), images.size(), manifestCrc, length, crc(0, index.get() + 32, written - 32));
  return index;
}
}  // namespace OptimizerFormat
