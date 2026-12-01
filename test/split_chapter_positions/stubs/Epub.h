#pragma once
#include <Print.h>

#include <string>
#include <vector>

struct Epub {
  std::string path = "sample.epub";
  std::vector<std::string> hrefs = {"chapter.xhtml", "chapter__ci_section_002.xhtml", "notes.xhtml"};
  std::string manifest;
  bool shortRead = false;
  struct SpineItem {
    std::string href;
  };
  const std::string& getPath() const { return path; }
  int getSpineItemsCount() const { return static_cast<int>(hrefs.size()); }
  SpineItem getSpineItem(int index) const { return {hrefs.at(index)}; }
  bool getItemSize(const char*, size_t* size) const {
    *size = manifest.size();
    return !manifest.empty();
  }
  bool readItemContentsToStream(const char*, Print& out, size_t) const {
    const size_t length = manifest.size() - static_cast<size_t>(shortRead);
    return out.write(reinterpret_cast<const uint8_t*>(manifest.data()), length) == length;
  }
};
