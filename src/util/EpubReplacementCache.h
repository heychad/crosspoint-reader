#pragma once
#include <string>

namespace epubcache {
// Remove data the EPUB reader can rebuild at this book's cache path.
bool clearDerived(const std::string& cachePath);
}  // namespace epubcache
