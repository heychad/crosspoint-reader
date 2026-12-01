#include "SplitChapterPositions.h"

#include <Epub.h>
#include <Epub/ReferencePageMap.h>
#include <Txt.h>

#include <charconv>
#include <cstring>
#include <string_view>

namespace {
constexpr char kManifest[] = "META-INF/x-locations.json";
constexpr std::string_view kFragment = "/body/DocFragment[";

bool splitFilename(std::string_view href) {
  const auto dot = href.rfind('.');
  constexpr std::string_view marker = "__ci_section_";
  if (dot == href.npos || dot < marker.size() + 3) return false;
  const auto suffix = href.substr(dot - marker.size() - 3, marker.size() + 3);
  return strncasecmp(suffix.data(), marker.data(), marker.size()) == 0 &&
         suffix.substr(marker.size()).find_first_not_of("0123456789") == href.npos;
}

bool indexValue(std::string_view value, unsigned& result) {
  if (value.empty()) return false;
  const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
  return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() && result > 0 && result <= UINT16_MAX;
}

struct Child {
  std::string_view name;
  unsigned index = 1;
  size_t bracket = 0, end = 0;
};

bool childAt(std::string_view xpath, size_t pos, unsigned depth, Child& child) {
  for (unsigned i = 0; i <= depth; ++i) {
    if (pos >= xpath.size() || xpath[pos] != '/') return false;
    const size_t start = ++pos;
    const size_t delimiter = xpath.find_first_of("/.", start);
    const size_t end = delimiter == xpath.npos ? xpath.size() : delimiter;
    const auto step = xpath.substr(start, end - start);
    const auto bracket = step.find('[');
    if (i == depth) {
      child.name = step.substr(0, bracket);
      if (child.name.empty() || child.name == "text()") return false;
      child.end = end;
      child.bracket = bracket == step.npos ? end : start + bracket;
      return bracket == step.npos ||
             (step.back() == ']' && indexValue(step.substr(bracket + 1, step.size() - bracket - 2), child.index));
    }
    pos = end;
  }
  return false;
}

class ManifestWriter final : public Print {
 public:
  ManifestWriter(uint8_t* dest, size_t size) : dest(dest), size(size) {}
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t count) override {
    if (count > size - written) return 0;
    memcpy(dest + written, data, count);
    written += count;
    return count;
  }
  size_t written = 0;

 private:
  uint8_t* dest;
  const size_t size;
};
}  // namespace

SplitChapterPositions::State SplitChapterPositions::mapForFilename(const Epub& book, bool structural,
                                                                   std::string& xpath) {
  SplitChapterPositions source;
  const auto state = source.load(book);
  if (state == State::Split && (!structural || !source.toOriginal(xpath))) return State::Unavailable;
  return state;
}

SplitChapterPositions::State SplitChapterPositions::load(const Epub& book) {
  document.clear();
  state = State::Unavailable;
  if (Txt::isTxtOrMd(book.getPath())) return state = State::Original;
  const int count = book.getSpineItemsCount();
  if (count <= 0) return state;
  size_t length = 0;
  if (book.getItemSize(kManifest, &length)) {
    if (!length || length > ReferencePageMap::MAX_MANIFEST_BYTES) return state;
    auto buffer = HalMemory::allocatePsram(length);
    if (!buffer) return state;
    ManifestWriter writer(buffer.get(), length);
    if (!book.readItemContentsToStream(kManifest, writer, 512) || writer.written != length) return state;
    if (parse(buffer.get(), length, count) != State::Original) return state;
  }
  // Older split editions may have lost their manifest. Local spine numbers would
  // silently overwrite an original edition's position under the same filename.
  for (int i = 0; i < count; ++i) {
    const auto href = book.getSpineItem(i).href;
    if (href.empty() || splitFilename(href)) return state = State::Unavailable;
  }
  return state = State::Original;
}

SplitChapterPositions::State SplitChapterPositions::parse(const uint8_t* bytes, size_t length, int currentSpines) {
  document.clear();
  state = State::Unavailable;
  if (!bytes || !length || length > ReferencePageMap::MAX_MANIFEST_BYTES) return state;
  JsonDocument filter(&allocator);
  filter["sourceSpineMap"] = true;
  filter["chapterGroups"][0]["index"] = true;
  if (filter.overflowed() || deserializeJson(document, bytes, length, DeserializationOption::Filter(filter)) ||
      !document.is<JsonObject>())
    return state;
  const JsonObjectConst root = document.as<JsonObjectConst>();
  if (!root["sourceSpineMap"].is<JsonVariantConst>()) {
    if (root["chapterGroups"].size()) return state;
    return state = State::Original;
  }
  const JsonObjectConst map = root["sourceSpineMap"];
  const JsonArrayConst rows = map["spine"];
  const unsigned originals = map["spineCount"] | 0U;
  if (map["version"] != 1 || !originals || currentSpines <= 0 || rows.size() != static_cast<unsigned>(currentSpines) ||
      rows.size() > ReferencePageMap::MAX_SPINE_ENTRIES || originals > rows.size())
    return state;
  int previous = -1, previousDepth = -1;
  unsigned ordinal = 0;
  JsonDocument counts(&allocator);
  for (JsonObjectConst row : rows) {
    const int source = row["sourceSpineIndex"] | -1;
    if ((row["index"] | -1) != static_cast<int>(ordinal++) || source < previous || source < 0 || source > previous + 1)
      return state;
    const int depth = row["containerDepth"] | 0;
    const JsonArrayConst ranges = row["childRanges"];
    if ((!row["containerDepth"].isNull() && !row["containerDepth"].is<uint8_t>()) || depth < 0 || depth >= 16 ||
        ranges.size() > 255 || (!row["childRanges"].isNull() && ranges.isNull()))
      return state;
    if (source != previous)
      counts.clear();
    else if (previousDepth < 0 || previousDepth != depth || !ranges.size())
      return state;
    previous = source;
    previousDepth = ranges.size() ? depth : -1;
    for (JsonObjectConst range : ranges) {
      const auto name = range["name"].as<JsonString>();
      if (name.isNull() || !name.size() || name.size() > 11 ||
          std::string_view(name.c_str(), name.size()).find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-:") !=
              std::string_view::npos ||
          !range["offset"].is<uint16_t>() || !range["count"].is<uint16_t>())
        return state;
      const unsigned offset = range["offset"], n = range["count"];
      // Pack the previous section and end offset for this tag into one bounded JSON value.
      const uint32_t prior = counts[name.c_str()] | 0U;
      if (!n || offset + n > UINT16_MAX || offset != (prior & UINT16_MAX) || ordinal == (prior >> 16)) return state;
      counts[name.c_str()] = (static_cast<uint32_t>(ordinal) << 16) | (offset + n);
      if (counts.overflowed()) return state;
    }
  }
  if (previous + 1 != static_cast<int>(originals)) return state;
  return state = State::Split;
}

bool SplitChapterPositions::toOriginal(std::string& xpath) const { return translate(xpath, true); }
bool SplitChapterPositions::toSplit(std::string& xpath) const { return translate(xpath, false); }

bool SplitChapterPositions::translate(std::string& xpath, bool outward) const {
  if (state != State::Split) return state == State::Original;
  const size_t close = xpath.find(']');
  unsigned fragment;
  if (xpath.compare(0, kFragment.size(), kFragment) != 0 || close == xpath.npos ||
      !indexValue(std::string_view(xpath).substr(kFragment.size(), close - kFragment.size()), fragment))
    return false;
  const auto tail = std::string_view(xpath).substr(close + 1);
  const bool start = tail.empty() || tail == ".0" || tail == "/body" || tail == "/body.0";
  if (!start && tail.substr(0, 6) != "/body/") return false;
  for (JsonObjectConst row : document["sourceSpineMap"]["spine"].as<JsonArrayConst>()) {
    const unsigned local = row["index"], original = row["sourceSpineIndex"];
    if ((outward ? local : original) + 1 != fragment) continue;
    const JsonArrayConst ranges = row["childRanges"];
    if (!ranges.isNull() && ranges.size() && !(start && !outward)) {
      Child child;
      if (!childAt(xpath, close + 6, row["containerDepth"] | 0U, child)) return false;
      unsigned index = 0;
      for (JsonObjectConst range : ranges) {
        const char* name = range["name"];
        if (child.name.size() != strlen(name) || strncasecmp(name, child.name.data(), child.name.size())) continue;
        const unsigned offset = range["offset"], count = range["count"];
        if (outward && child.index <= count) index = offset + child.index;
        if (!outward && child.index > offset && child.index <= offset + count) index = child.index - offset;
        break;
      }
      if (!index) continue;
      if (index != child.index)
        xpath.replace(child.bracket, child.end - child.bracket, "[" + std::to_string(index) + "]");
    }
    xpath.replace(kFragment.size(), close - kFragment.size(), std::to_string((outward ? original : local) + 1));
    return true;
  }
  return false;
}
