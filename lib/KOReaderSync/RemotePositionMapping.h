#pragma once

#include <ProgressMapper.h>
#include <SplitChapterPositions.h>

// The caller holds the render lock and framebuffer loan while consulting section layout.
inline std::optional<CrossPointPosition> mapSyncPosition(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer,
                                                         const KOReaderProgress& progress, int localSpine,
                                                         int localPages, const SplitChapterPositions& source,
                                                         SplitChapterPositions::State coordinates,
                                                         bool recovering = false) {
  if (coordinates == SplitChapterPositions::State::Unavailable) return {};
  const bool split = coordinates == SplitChapterPositions::State::Split;
  SavedProgressPosition location{progress.progress, progress.percentage};
  if (split && location.xpath.empty() && progress.position) location.xpath = progress.position->xpath;
  if (split && !location.xpath.empty() && !source.toSplit(location.xpath)) return {};
  auto mapped = ProgressMapper::toCrossPoint(epub, location, renderer, localSpine, localPages);
  if (mapped.hasVisibleTextOffset) return mapped;
  if (split && !location.xpath.empty()) return {};
  if (!split && progress.position) {
    const bool sameXPath = progress.position->xpath == progress.progress;
    if (auto rich = ProgressMapper::fromRichPosition(epub, *progress.position, renderer, sameXPath)) return rich;
  }
  if (recovering) return {};
  return mapped;
}
