#include "EpubReaderActivity.h"

#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "activities/util/ConfirmationActivity.h"
#include "util/ReadFolder.h"

void EpubReaderActivity::initializeCompletionPrompt() {
  completionPrompt.configure(-1, 1.0f);
  if (!epub) return;
  const auto& map = epub->getReferencePages();
  auto position = map.locationTarget(9900);
  if (!position) position = map.targetPercent(99);
  if (position) {
    completionPrompt.configure(position->spineIndex, position->fraction);
    return;
  }
  const size_t total = epub->getBookSize();
  if (!total) return;
  // Fall back to the existing byte-weighted EPUB progress.
  const size_t target = total - total / 100;
  const int spine = epub->getSpineIndexForSize(target);
  if (spine < 0) return;
  const size_t before = spine > 0 ? epub->getCumulativeSpineItemSize(spine - 1) : 0;
  const size_t through = epub->getCumulativeSpineItemSize(spine);
  if (through <= before || target < before || target > through) return;
  const auto fraction = static_cast<float>(static_cast<double>(target - before) / (through - before));
  completionPrompt.configure(spine, std::clamp(fraction, 0.0f, 1.0f));
}

void EpubReaderActivity::observeCompletionPosition() {
  if (footnoteDepth || !section) return;
  const int pages = section->estimatedTotalPages();
  bool completed = false;
  if (pages <= 0 || section->currentPage < 0 || !readingStats.completionStatus(completed)) return;
  completionPrompt.observe(currentSpineIndex, static_cast<float>(section->currentPage) / pages, completed);
}

bool EpubReaderActivity::showQueuedCompletionPrompt() {
  std::unique_ptr<ConfirmationActivity> prompt;
  {
    RenderLock lock;
    if (!completionPrompt.queued() || inputOverPage()) return false;
    bool completed = false;
    if (!readingStats.completionStatus(completed) || completed
#if !defined(CROSSPOINT_EXPERIMENTAL_DEFERRED_AUTOMATION)
        || (SETTINGS.moveFinishedToReadFolder && !isInReadFolder(bookPath))
#endif
    ) {
      completionPrompt.shown();
      return false;
    }
    prompt = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_COMPLETION_PROMPT_TITLE),
                                                     tr(STR_COMPLETION_PROMPT_BODY));
    if (!prompt) {
      LOG_ERR("ERS", "Could not allocate completion prompt");
      completionPrompt.retryOnNextExit();
      return false;
    }
    readingStats.pause();
    completionPrompt.shown();
    pendingManualTurn = 0;
    pendingManualTurnTouch = false;
  }
  startActivityForResult(std::move(prompt), [this](const ActivityResult& result) {
    {
      RenderLock lock;
      lastPageTurnTime = millis();
    }
    if (result.isCancelled)
      requestUpdate();
    else
      handleCompletionAttempt(false);
  });
  return true;
}

#endif
