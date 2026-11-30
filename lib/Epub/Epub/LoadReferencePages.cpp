#include <Epub.h>
#include <Memory.h>
#include <Txt.h>

#include "ReferencePageParser.h"

void Epub::loadReferencePages() {
  referencePages.clear();
  if (Txt::isTxtOrMd(getPath())) return;
  constexpr char manifest[] = "META-INF/x-locations.json";
  size_t size = 0;
  if (!getItemSize(manifest, &size) || !size || size > ReferencePageMap::MAX_MANIFEST_BYTES) return;
  auto parser = makeUniqueNoThrow<ReferencePageParser>(referencePages, getSpineItemsCount());
  if (!parser || !parser->ready() || !readItemContentsToStream(manifest, *parser, 512) || !parser->finish())
    referencePages.clear();
}
