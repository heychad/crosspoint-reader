#include "EpubReaderActivity.h"

#include <BlePageTurner.h>
#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>
#include <Epub/hyphenation/Hyphenator.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <TrustedTime.h>
#include <Utf8.h>
#include <WiFi.h>
#include <esp_system.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>

#include "../../util/BookmarkFile.h"
#include "BookDictionaryFontSelectActivity.h"
#include "BookDictionarySelectActivity.h"
#include "BookmarkEntry.h"
#include "ChapterBuildGate.h"
#include "ClipSelectionActivity.h"
#include "ClippingStore.h"
#include "CrossInkBookmarksActivity.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "DictionaryWordSelectActivity.h"
#include "EpubReaderBookmarksActivity.h"
#include "EpubReaderChapterSelectionActivity.h"
#include "EpubReaderClippingListActivity.h"
#include "EpubReaderFootnoteSelectActivity.h"
#include "EpubReaderPercentSelectionActivity.h"
#include "EpubReaderUtils.h"
#include "EpubRenderTiming.h"
#include "KOReaderCredentialStore.h"
#include "KOReaderSyncActivity.h"
#include "LookupHistoryActivity.h"
#include "MappedInputManager.h"
#include "ProgressMapper.h"
#include "QrDisplayActivity.h"
#include "ReaderActivity.h"
#include "ReaderFontSizes.h"
#include "ReaderLineSpacing.h"
#include "ReaderToolbarUi.h"
#include "ReaderUtils.h"
#include "ReadingStatsStore.h"
#include "RecentBooksStore.h"
#include "SdCardFont.h"
#include "SdCardFontSystem.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/settings/ClearCacheActivity.h"
#include "activities/settings/EnumSelectionActivity.h"
#include "activities/settings/HomeButtonSettingsActivity.h"
#include "activities/settings/ReaderBarsSettingsActivity.h"
#include "activities/settings/SettingsActivity.h"
#include "activities/settings/TextSettingsActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/IntervalSelectionActivity.h"
#include "clippings/ClippingText.h"
#include "clippings/ClippingsManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "personalization/AutoTurnInterval.h"
#include "personalization/PublisherPageRenderer.h"
#include "personalization/ReaderBarRenderer.h"
#include "personalization/ReaderFontCycle.h"
#include "util/BookmarkUtil.h"
#include "util/ButtonNavigator.h"
#include "util/ReadFolder.h"
#include "util/ScreenshotUtil.h"

namespace {
// The X4 Pro and X4 Classic carry the X4's panel but sit outside isXteinkDevice()
// (that helper also gates power management). Overlay refresh choices are per-panel:
// this family runs the grayscale anti-aliasing pass, so chrome painted over a
// fresh page needs the HALF ghost-cleanup and closing re-renders the page.
bool xteinkClassPanel() {
  return gpio.isXteinkDevice() || BoardConfig::isX4Pro() || BoardConfig::isX4Classic() || BoardConfig::isEegoA4();
}

constexpr int PAGE_TURN_RATES[] = {1, 1, 3, 6, 12};
constexpr float bookmarkProgressEpsilon = 0.0001f;
constexpr int CLIP_SELECTION_PAGE_WINDOW = 3;

// Word i's font: headings and CSS font-size runs can differ from the section font.
int clippingWordFont(const GfxRenderer& renderer, const int fontId, const TextBlock& block, const uint16_t i) {
  return TextBlock::renderFontId(renderer, block.wordFontId(i, fontId), fontId);
}

Rect clippingWordRect(const GfxRenderer& renderer, const int fontId, const PageLine& line, const uint16_t i,
                      const int top, const int left, const int wordWidth) {
  const auto& block = line.getBlock();
  const int wordFont = clippingWordFont(renderer, fontId, *block, i);
  const char* text = block->wordText(i);
  const auto style = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
  const int skipX =
      clippingText::hasEmSpacePrefix(text) ? renderer.getTextAdvanceX(wordFont, "\xe2\x80\x83", style) : 0;
  int width = wordWidth - skipX;
  if (i + 1 < block->wordCount() && block->wordXpos(i + 1) > block->wordXpos(i)) {
    width = std::min(width, static_cast<int>(block->wordXpos(i + 1) - block->wordXpos(i) - skipX));
  }
  const int lineFont = TextBlock::renderFontId(renderer, block->blockFontId(fontId), fontId);
  return Rect{left + line.xPos + block->wordXpos(i) + skipX,
              top + line.yPos + block->getRubyShift(renderer.getFontAscenderSize(lineFont)) +
                  block->wordYOffset(renderer, fontId, i),
              width, renderer.getLineHeight(wordFont)};
}

int clampPercent(int percent) {
  if (percent < 0) {
    return 0;
  }
  if (percent > 100) {
    return 100;
  }
  return percent;
}

constexpr char READ_FOLDER[] = "/read";

struct ProgressRange {
  float start;
  float end;
};

ProgressRange getPageProgressRange(const std::shared_ptr<Epub>& epub, const int spineIndex, const int page,
                                   const int pageCount) {
  if (pageCount <= 1) {
    return {epub->calculateProgress(spineIndex, 0.0f), epub->calculateProgress(spineIndex, 1.0f)};
  }

  const float step = 1.0f / static_cast<float>(pageCount - 1);
  const float anchor = std::clamp(static_cast<float>(page) * step, 0.0f, 1.0f);
  const float start = std::max(0.0f, anchor - (step * 0.5f));
  const float end = std::min(1.0f, anchor + (step * 0.5f));
  return {epub->calculateProgress(spineIndex, start), epub->calculateProgress(spineIndex, end)};
}

bool bookmarkMatchesProgress(const BookmarkEntry& bookmark, const int spineIndex, const int page, const int pageCount,
                             const ProgressRange& pageRange) {
  if (bookmark.computedSpineIndex == spineIndex && bookmark.computedChapterPageCount == pageCount &&
      bookmark.computedChapterProgress == page) {
    return true;
  }

  const float bookmarkProgress = std::clamp(bookmark.percentage, 0.0f, 1.0f);
  return bookmarkProgress + bookmarkProgressEpsilon >= pageRange.start &&
         bookmarkProgress - bookmarkProgressEpsilon <= pageRange.end;
}

std::string buildReadFolderDestination(const std::string& srcPath) {
  const size_t lastSlash = srcPath.rfind('/');
  const std::string filename = (lastSlash != std::string::npos) ? srcPath.substr(lastSlash + 1) : srcPath;

  Storage.mkdir(READ_FOLDER);
  std::string dstPath = std::string(READ_FOLDER) + "/" + filename;
  if (!Storage.exists(dstPath.c_str())) {
    return dstPath;
  }

  const size_t dotPos = filename.rfind('.');
  const std::string base = (dotPos != std::string::npos) ? filename.substr(0, dotPos) : filename;
  const std::string ext = (dotPos != std::string::npos) ? filename.substr(dotPos) : "";
  int suffix = 2;
  do {
    dstPath = std::string(READ_FOLDER) + "/" + base + " (" + std::to_string(suffix) + ")" + ext;
    suffix++;
  } while (Storage.exists(dstPath.c_str()) && suffix < 100);
  return dstPath;
}

void moveFinishedBookToReadFolder(const std::string& srcPath, const std::string& dstPath,
                                  const std::string& oldCachePath) {
  LOG_INF("ERS", "Moving finished epub: %s -> %s", srcPath.c_str(), dstPath.c_str());
  const std::string newCachePath = "/.crosspoint/epub_" + std::to_string(std::hash<std::string>{}(dstPath));
  if (!BookReaderPreferences::prepareMove(oldCachePath, srcPath)) {
    LOG_ERR("ERS", "Could not preserve preferences for finished-book move; leaving book in place");
    return;
  }
  readingstats::BookMove statsMove(oldCachePath, newCachePath, srcPath);
  if (!statsMove.prepare()) {
    LOG_ERR("ERS", "Could not prepare statistics for finished-book move; leaving book in place");
    return;
  }
  if (!ClippingStore::moveBook(srcPath, dstPath)) {
    LOG_ERR("ERS", "Failed to move finished book and clippings to '/Read' folder");
    return;
  }

  // Protected-book sidecars travel with the book; a protected book separated
  // from its key no longer opens, so a failed move rolls everything back.
  static constexpr const char* SIDECARS[] = {".key", ".rights"};
  for (size_t i = 0; i < std::size(SIDECARS); i++) {
    const std::string from = srcPath + SIDECARS[i];
    if (!Storage.exists(from.c_str())) continue;
    const std::string to = dstPath + SIDECARS[i];
    if (Storage.rename(from.c_str(), to.c_str())) continue;
    LOG_ERR("ERS", "Failed to move sidecar %s -> %s", from.c_str(), to.c_str());
    for (size_t j = 0; j < i; j++) {
      Storage.rename((dstPath + SIDECARS[j]).c_str(), (srcPath + SIDECARS[j]).c_str());
    }
    if (!Storage.rename(dstPath.c_str(), srcPath.c_str())) {
      LOG_ERR("ERS", "Failed to restore epub after sidecar move failure: %s -> %s", dstPath.c_str(), srcPath.c_str());
    }
    return;
  }

  statsMove.commit();
  bool cacheMoved = false;
  if (!oldCachePath.empty() && Storage.exists(oldCachePath.c_str())) {
    cacheMoved = Storage.rename(oldCachePath.c_str(), newCachePath.c_str());
    if (!cacheMoved) {
      LOG_ERR("ERS", "Failed to rename cache dir %s -> %s (non-fatal)", oldCachePath.c_str(), newCachePath.c_str());
    }
  }

  RECENT_BOOKS.updatePath(srcPath, dstPath, oldCachePath, cacheMoved ? newCachePath : oldCachePath);
  if (APP_STATE.openEpubPath == srcPath) {
    APP_STATE.openEpubPath = dstPath;
    APP_STATE.saveToFile();
  }
}

// A button contact is closed right now. Reads the Xteink ADC ladder, power pin, and T5S3 expander
// key only; on other boards a press stops the build once the loop has debounced it.
bool buttonContactClosed() { return gpio.rawInputActive(); }

}  // namespace

EpubReaderActivity::~EpubReaderActivity() {
  ImageBlock::setExtractor(nullptr, nullptr);
  // ActivityManager destroys activities with its RenderLock already held;
  // taking another here self-deadlocks (renderingMutex is non-recursive).
  settleOverlayRefresh();
  discardOverlayPage();  // free the overlay's page snapshot if one is held
  // A radio still stopped for this book's build may start again in the next one.
  if (radioReleasedForBuild.load()) bleturner::afterPaint();

  if (footnoteDepth > 0 && epub) saveLinkStack();

  section.reset();
  CLIPPINGS.unload();
  if (pendingReadFolderMove && epub) {
    const std::string srcPath = epub->getPath();
    const std::string oldCachePath = epub->getCachePath();
    const std::string dstPath = buildReadFolderDestination(srcPath);
    epub.reset();
    moveFinishedBookToReadFolder(srcPath, dstPath, oldCachePath);
  } else {
    epub.reset();
  }
}

void EpubReaderActivity::prepareReaderSettings() {
  BookReaderSettings settings;
  bookPreferences.load(Epub::cachePathForFilePath(bookPath, "/.crosspoint"), bookPath, settings);
  SETTINGS.beginBookReaderSettings(settings);
  bookSettingsActive = true;
}

bool EpubReaderActivity::saveBookReaderSettings() {
  if (!bookSettingsActive) return true;
  BookReaderSettings settings;
  {
    RenderLock lock;
    settings = SETTINGS.captureBookReaderSettings();
  }
  return persistBookReaderSettings(settings);
}

bool EpubReaderActivity::saveBookReaderSettingsLocked() {
  return !bookSettingsActive || persistBookReaderSettings(SETTINGS.captureBookReaderSettings());
}

bool EpubReaderActivity::persistBookReaderSettings(const BookReaderSettings& settings) {
  const bool saved = bookPreferences.save(settings);
  if (!saved) pendingBookSettingsSaveError.store(true);
  return saved;
}

ReaderRenderSpec EpubReaderActivity::effectiveRenderSpec(uint16_t width, uint16_t height, int spine) const {
  auto spec = renderRecovery.spec(SETTINGS.readerRenderSpec(width, height), spine);
  if (spec.hyphenationEnabled && epub) spec.hyphenationIdentity = Hyphenator::patternIdentity(epub->getLanguage());
  return spec;
}

bool EpubReaderActivity::tryRenderRecovery() {
  if (!section) return false;
  if (!renderRecovery.retry(section->lastBuildFailure(),
                            SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight), currentSpineIndex)) {
    renderRecovery.cancelTrial();
    return false;
  }
  if (!pendingReferenceJump && !pendingPercentJump && !pendingPageJump && pendingAnchor.empty() && !pendingOffsetJump) {
    if (visibleOffsetSpine == currentSpineIndex && currentPageVisibleOffset)
      pendingOffsetJump = currentPageVisibleOffset;
    else if (cachedSpineIndex == currentSpineIndex && cachedVisibleTextOffset)
      pendingOffsetJump = cachedVisibleTextOffset;
  }
  section.reset();
  buildPopupPending = false;
  partialRebuildStartFailed = false;
  backgroundBuildFailedSpine = -1;
  buildHeapPaused = false;
  automaticPageTurnActive = false;
  requestUpdate();
  return true;
}

void EpubReaderActivity::onExit() {
  if (!saveBookReaderSettingsLocked()) LOG_ERR("ERS", "Book preferences were not saved on exit");
  ReaderActivity::onExit();
  if (bookSettingsActive) SETTINGS.endBookReaderSettings();
  bookSettingsActive = false;
}

void EpubReaderActivity::prepareForSleep() {
  if (!saveBookReaderSettingsLocked()) LOG_ERR("ERS", "Book preferences were not saved before sleep");
  ReaderActivity::prepareForSleep();
}

#if defined(CROSSPOINT_EXPERIMENTAL_PAGE_OVERLAY)
uint32_t EpubReaderActivity::sleepPageLayoutSignature() const {
  uint32_t signature =
      readerRenderSpecSignature(effectiveRenderSpec(buildViewportWidth, buildViewportHeight, currentSpineIndex));
  signature = (signature ^ SETTINGS.paragraphIndentSpaces) * 16777619U;
  signature = (signature ^ SETTINGS.fontPointSize) * 16777619U;
  signature = (signature ^ SETTINGS.fontFamily) * 16777619U;
  for (const char* name = SETTINGS.sdFontFamilyName; *name; ++name)
    signature = (signature ^ static_cast<uint8_t>(*name)) * 16777619U;
  return signature ? signature : 1U;
}

std::unique_ptr<Page> EpubReaderActivity::rebuildPageForSleep(const uint16_t width, const uint16_t height) {
  if (!epub || currentSpineIndex < 0 || currentSpineIndex >= epub->getSpineItemsCount() ||
      (section && section->isBuilding()))
    return {};
  const ChapterPosition position = chapterPosition();
  if (position.pageIndex < 0 || (position.hasTotal() && position.pageIndex >= position.totalPages)) return {};
  auto offset = visibleOffsetSpine == currentSpineIndex ? currentPageVisibleOffset : std::nullopt;
  if (!offset && cachedSpineIndex == currentSpineIndex) offset = cachedVisibleTextOffset;
  if (!offset && section && section->currentPage < section->pageCount)
    offset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(section->currentPage));

  // Keep the reader's position and settings intact for its exit events. Only
  // rebuildable section data changes; the original section has no open builder.
  const ReaderRenderSpec base = SETTINGS.readerRenderSpec(width, height);
  EpubRenderRecovery recovery = renderRecovery;
  const auto hasBuildRoom = [] {
    const auto heap = HalMemory::getDefaultHeap();
    return heap.freeBytes >= BACKGROUND_BUILD_MIN_FREE_HEAP && heap.largestBlockBytes >= BACKGROUND_BUILD_MIN_MAX_ALLOC;
  };
  if (!makeRoomForChapterBuild()) return {};
  for (;;) {
    if (!hasBuildRoom()) return {};
    auto rebuilt = makeUniqueNoThrow<Section>(epub, currentSpineIndex, renderer);
    if (!rebuilt) return {};
    auto spec = recovery.spec(base, currentSpineIndex);
    if (spec.hyphenationEnabled) spec.hyphenationIdentity = Hyphenator::patternIdentity(epub->getLanguage());
    const bool loaded = rebuilt->loadSectionFile(spec);
    const auto targetAvailable = [&] {
      if (!rebuilt->isBuilding() && !rebuilt->isPartial()) return rebuilt->pageCount > 0;
      if (!offset) return position.pageIndex < rebuilt->pageCount;
      if (rebuilt->isBuilding()) return rebuilt->buildReachedVisibleTextOffset(*offset);
      if (rebuilt->pageCount == 0) return false;
      const auto last = rebuilt->getVisibleTextOffsetForPage(rebuilt->pageCount - 1);
      return last && *offset <= *last;
    };
    bool ready = loaded && targetAvailable();
    if (!ready) {
      if (!hasBuildRoom()) return {};
      {
        GfxRenderer::FrameBufferLoan loan(renderer);
        ready = rebuilt->startBuild(spec);
      }
      while (ready && !rebuilt->isBuildComplete() && !targetAvailable()) {
        if (!hasBuildRoom()) return {};
        ready = rebuilt->buildSomeMore(BUILD_PAGES_PER_CHUNK);
        vTaskDelay(1);
      }
    }
    if (!ready) {
      const auto failure = rebuilt->lastBuildFailure();
      rebuilt.reset();
      if (!recovery.retry(failure, base, currentSpineIndex)) return {};
      continue;
    }
    if (rebuilt->pageCount == 0) return {};
    int pageNumber = std::min(position.pageIndex, static_cast<int>(rebuilt->pageCount) - 1);
    if (offset) {
      const auto mapped = rebuilt->getPageForVisibleTextOffset(*offset);
      if (!mapped) return {};
      pageNumber = *mapped;
    }
    auto page = rebuilt->loadPage(pageNumber);
    // Destruction suspends an unfinished build and releases its parser before
    // the page's fonts and images are prepared for drawing.
    rebuilt.reset();
    return page;
  }
}

bool EpubReaderActivity::restorePageForSleep(SleepPageTarget target) {
  if (!epub || !renderer.hasFrameBuffer()) return false;
  ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
  const auto layout = readerPageLayout();
  auto* fonts = renderer.getFontCacheManager();
  if (!fonts) return false;
  std::unique_ptr<Page> page;
  const bool currentLayout = layout.width == buildViewportWidth && layout.height == buildViewportHeight &&
                             renderedSleepLayout != 0 && renderedSleepLayout == sleepPageLayoutSignature();
  if (currentLayout && section && section->currentPage >= 0 && section->currentPage < section->pageCount)
    page = section->loadPage(section->currentPage);
  // Release any modal page snapshot before an optional parser/build allocation.
  settleOverlayRefresh();
  discardOverlayPage();
  if (!page) page = rebuildPageForSleep(layout.width, layout.height);
  if (!page) return false;
  if (target == SleepPageTarget::Display) {
    renderer.clearScreen();
    renderContents(std::move(page), layout.top, layout.right, layout.bottom, layout.left);
    return true;
  }
  ImageBlock::clearRenderFailures();
  struct ImageCacheRelease {
    ~ImageCacheRelease() { ImageBlock::releaseRenderCache(); }
  } imageCacheRelease;
  const int fontId = SETTINGS.getReaderFontId();
  auto scope = fonts->createPrewarmScope();
  page->render(renderer, fontId, layout.left, layout.top);
  if (SETTINGS.publisherPageNumbers)
    drawPublisherPageMarkers(renderer, *page, layout.top, layout.top + layout.height, layout.left);
  renderStatusBar();
  scope.endScanAndPrewarm();
  renderer.clearScreen();
  const bool wasDithered = renderer.imagesDitheredInBw();
  renderer.setDitherImagesInBw(true);
  drawClippingHighlights(*page, fontId, layout.top, layout.left);
  page->renderWithRuling(renderer, fontId, layout.left, layout.top, layout.left + layout.width,
                         layout.top + layout.height, SETTINGS.getReaderLineCompression(), SETTINGS.ruledLines);
  if (SETTINGS.publisherPageNumbers)
    drawPublisherPageMarkers(renderer, *page, layout.top, layout.top + layout.height, layout.left);
  renderStatusBar();
  renderer.setDitherImagesInBw(wasDithered);
  return true;
}
#endif

void EpubReaderActivity::resetBookReaderSettings() {
  // Persist first so a failed SD write leaves the visible book settings intact.
  if (!bookPreferences.save({}, true)) {
    pendingBookSettingsSaveError.store(true);
    requestUpdate();
    return;
  }
  {
    RenderLock lock;
    if (section) {
      rememberCurrentContentOffset();
      cachedSpineIndex = currentSpineIndex;
      cachedChapterTotalPageCount = section->pageCount;
      nextPageNumber = section->currentPage;
    }
    section.reset();
    renderRecovery.reset();
    showRenderRecoveryMessage = false;
    SETTINGS.resetBookReaderSettings();
    autoTurnOption = 0;
    if (automaticPageTurnActive) {
      pageTurnDuration = autoturn::DefaultSeconds * 1000UL;
      lastPageTurnTime = millis();
    }
    ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
    appliedOrientation = SETTINGS.orientation;
    sdFontSystem.ensureLoaded(renderer);
  }
  requestUpdate();
}

void EpubReaderActivity::onEnter() {
  ReaderActivity::onEnter();
  if (epub && pendingSavedView) openSavedView(*pendingSavedView);
}

bool EpubReaderActivity::loadBook() {
  auto loadedEpub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");
  if (!loadedEpub) {
    LOG_ERR("ERS", "Failed to allocate EPUB object");
    return false;
  }

  const bool uncached = !Storage.exists((loadedEpub->getCachePath() + "/book.bin").c_str());
  if (uncached) {
    disableFastInitialRefresh();
    GUI.drawPopup(renderer, tr(STR_INDEXING));
  }

  bool loaded;
  {
    std::optional<GfxRenderer::FrameBufferLoan> loan;
    if (uncached) loan.emplace(renderer);
    loaded = loadedEpub->load(true, SETTINGS.embeddedStyle == 0);
    if (loaded) loadedEpub->loadReferencePages();
  }
  if (!loaded) {
    // Surfaced by handleLoadFailure() as a dialog; loadedEpub dies with this
    // scope, so carry the reason out in a member.
    loadProtectionError = loadedEpub->getProtectionError();
    LOG_ERR("ERS", "Failed to load EPUB%s%s", loadProtectionError.empty() ? "" : ": ", loadProtectionError.c_str());
    return false;
  }
  epub = std::move(loadedEpub);
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
  initializeCompletionPrompt();
#endif

  ImageBlock::clearRenderFailures();
  epub->loadOptimizerImageIndex();
  ImageBlock::setExtractor(
      epub.get(),
      [](void* ctx, const char* src, const char* dest) {
        return static_cast<Epub*>(ctx)->extractItemToFile(src, dest);
      },
      [](void* ctx, const char* href, int w, int h, const char* dest) {
        return static_cast<Epub*>(ctx)->seedOptimizerImageCache(href, w, h, dest);
      });

  epub->setupCacheDir();

  bool progressLoaded = false;
  HalFile f;
  if (Storage.openFileForRead("ERS", epub->getCachePath() + "/progress.bin", f)) {
    uint8_t data[10];
    int dataSize = f.read(data, sizeof(data));
    if (dataSize == 4 || dataSize == 6 || dataSize == 10) {
      progressLoaded = true;
      currentSpineIndex = data[0] + (data[1] << 8);
      nextPageNumber = data[2] + (data[3] << 8);
      if (nextPageNumber == UINT16_MAX) {
        LOG_DBG("ERS", "Ignoring stale last-page sentinel from progress cache");
        nextPageNumber = 0;
      }
      cachedSpineIndex = currentSpineIndex;
      LOG_DBG("ERS", "Loaded cache: %d, %d", currentSpineIndex, nextPageNumber);
    }
    if (dataSize == 6) {
      cachedChapterTotalPageCount = data[4] + (data[5] << 8);
    } else if (dataSize == 10) {
      cachedChapterTotalPageCount = data[4] + (data[5] << 8);
      cachedVisibleTextOffset = static_cast<uint32_t>(data[6]) | (static_cast<uint32_t>(data[7]) << 8) |
                                (static_cast<uint32_t>(data[8]) << 16) | (static_cast<uint32_t>(data[9]) << 24);
    }
  }

  if (!progressLoaded && currentSpineIndex == 0) {
    int textSpineIndex = epub->getSpineIndexForTextReference();
    if (textSpineIndex != 0) {
      currentSpineIndex = textSpineIndex;
      cachedVisibleTextOffset.reset();
      LOG_DBG("ERS", "Opened for first time, navigating to text reference at index %d", textSpineIndex);
    }
  }

  loadLinkStack();
  {
    RenderLock lock(*this);
    loadCachedBookmarks();
  }
  if (!CLIPPINGS.loadForBook(epub->getPath(), epub->getTitle(), epub->getAuthor(), "epub")) {
    LOG_ERR("CLIP", "Failed to load clippings for %s", epub->getPath().c_str());
  }
  return true;
}

ChapterPosition EpubReaderActivity::chapterPosition() const {
  if (section) return {section->currentPage, section->estimatedTotalPages()};
  return {nextPageNumber, cachedChapterTotalPageCount};
}

float EpubReaderActivity::bookFractionFor(const ChapterPosition& position) const {
  if (!epub || epub->getBookSize() == 0 || !position.hasTotal()) return 0;
  // The page index can run past the chapter's estimated total while it is still
  // building, so the fraction is clamped before the cast.
  const float fraction = epub->readerProgress(currentSpineIndex, position.chapterFraction());
  return std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : 0.0f;
}

int EpubReaderActivity::bookPercentFor(const ChapterPosition& position) const {
  return static_cast<int>(bookFractionFor(position) * 100.0f + 0.5f);
}

void EpubReaderActivity::openReaderMenu() {
  pendingManualTurn = 0;
  if (usesToolbarMenu()) {
    // Reached from a child activity's result handler (footnotes, bookmarks,
    // go-to-percent... cancelled back to the menu), so the framebuffer holds
    // that screen, not the page: re-render the page and let renderBook() put
    // the toolbar on top. The in-reader fast path is openOverlay().
    overlay = Overlay::Toolbar;
    focusedTool = 0;
    panelHoldJumped = false;
    panelCursorShown = !mappedInput.hasTouch();
    if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
    toolbarUi->begin();
    discardOverlayPage();
    requestUpdate();
    return;
  }
  // Child screens (chapter list, text settings) release the section to free its
  // pagination buffers; chapterPosition() covers that with the cached position.
  const ChapterPosition position = chapterPosition();
  const int bookProgressPercent = bookPercentFor(position);
  bool completionKnown = false;
  bool completed = false;
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
  {
    RenderLock lock;
    completionKnown = readingStats.completionStatus(completed);
  }
#endif

  std::string previewText;
  if (SETTINGS.readerMenuStyle == CrossPointSettings::READER_MENU_TABBED) {
    RenderLock lock;
    if (section) previewText = section->getTextFromSectionFile(textsettings::MAX_PREVIEW_TEXT_BYTES, true);
  }
  auto menuActivity = makeUniqueNoThrow<EpubReaderMenuActivity>(
      renderer, mappedInput, epub->getTitle(), position.displayPage(), position.totalPages, bookProgressPercent,
      SETTINGS.orientation, !currentPageFootnotes.empty(), !cachedBookmarks.empty(), CLIPPINGS.hasClippings(),
      selectedMenuAction, completionKnown, completed, isInReadFolder(bookPath), [this] { applyReaderTextSettings(); },
      std::move(previewText), automaticPageTurnActive ? autoTurnOption : 0,
      automaticPageTurnActive && autoTurnOption == 0, epub->getReferencePages().pageCount() > 0);
  if (!menuActivity) {
    LOG_ERR("ERS", "Could not allocate reader menu");
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(menuActivity), [this](const ActivityResult& result) {
    const auto& menu = std::get<MenuResult>(result.data);

    if (SETTINGS.orientation != menu.orientation) {
      applyOrientation(menu.orientation);
    }

    if (menu.pageTurnPresetEdited) toggleAutoPageTurn(menu.pageTurnOption);
    if (!result.isCancelled) {
      onReaderMenuConfirm(static_cast<EpubReaderMenuActivity::MenuAction>(menu.action));
    }
  });
}

// Runs on the render task, under its lock, right before every chapter build. The page turner's
// radio holds about 50 KB while it runs, and no heap figure taken before a build tells whether the
// build fits next to it (X3: with the radio up, 55 KB free and a 47 KB block, a 6 KB chapter ran
// out of memory). So the radio stops for every build and starts again once the chapter is built
// and its page is shown. A radio that did not stop within the module's 3 s, or a start still
// settling, usually lets go soon after: the build waits up to BUILD_ROOM_WAIT_MS more, then is
// refused rather than run next to it. The stop finishes on the main loop (the module's tick) and
// the start on its own task; neither needs the render lock this task holds.
bool EpubReaderActivity::makeRoomForChapterBuild() {
  bool asked = false;
  const auto roomMade = [this, &asked] {
    // The first ask stops the radio. A later one asks again only once a start that was still
    // settling has left the radio up.
    if (!radioReleasedForBuild.load() && (!asked || !bleturner::status().starting)) {
      radioReleasedForBuild = bleturner::beforeChapterBuild() != bleturner::BuildRelease::NotHeld;
    }
    asked = true;
    return chapterBuildMayRun(bleturner::status());
  };
  const auto nowMs = [] { return static_cast<uint32_t>(millis()); };
  const auto nap = [](const uint32_t ms) { delay(ms); };
  if (waitForBuildRoom(roomMade, nowMs, nap, BUILD_ROOM_WAIT_MS, BUILD_ROOM_STEP_MS)) return true;
  LOG_ERR("ERS", "Bluetooth radio still holds the heap after %u ms; chapter build refused",
          static_cast<unsigned>(BUILD_ROOM_WAIT_MS));
  return false;
}

bool EpubReaderActivity::reclaimBackgroundCachesIfNeeded(const bool hasRoom) {
  if (hasRoom) {
    backgroundCacheReclaimAttempted = false;
    return false;
  }
  if (backgroundCacheReclaimAttempted) return false;
  backgroundCacheReclaimAttempted = true;
  ImageBlock::releaseRenderCache();
  if (auto* cache = renderer.getFontCacheManager()) {
    cache->releaseInactiveSdFontCaches(SETTINGS.getReaderFontId());
  }
  return true;
}

bool EpubReaderActivity::buildTickHeapGate() {
  const auto hasRoom = [] {
    return ESP.getFreeHeap() >= BACKGROUND_BUILD_MIN_FREE_HEAP &&
           ESP.getMaxAllocHeap() >= BACKGROUND_BUILD_MIN_MAX_ALLOC;
  };
  bool ready = hasRoom();
  if (reclaimBackgroundCachesIfNeeded(ready)) ready = hasRoom();
  buildHeapPaused = !ready;
  return ready;
}

void EpubReaderActivity::showBuildPopup(GfxRenderer& renderer, int& pagesUntilFullRefresh) {
  if (!buildPopupPending || !renderer.hasFrameBuffer()) return;
  GUI.drawPopup(renderer, tr(STR_INDEXING));
  pagesUntilFullRefresh = 1;
  buildPopupPending = false;
}

// Debounced state of every button. Covers the frame between a raw release and its debounced
// release edge, which would otherwise run a build step before the page turn.
bool EpubReaderActivity::anyButtonPressed() const {
  using Button = MappedInputManager::Button;
  for (const Button button :
       {Button::Back, Button::Confirm, Button::Left, Button::Right, Button::Up, Button::Down, Button::Power}) {
    if (mappedInput.isPressed(button)) return true;
  }
  return false;
}

bool EpubReaderActivity::hasPendingReaderInput() const {
  return pendingManualTurn != 0 || buttonContactClosed() || anyButtonPressed() || mappedInput.touchContactsDown();
}

void EpubReaderActivity::prewarmNextPageWhenIdle() {
  constexpr unsigned long IDLE_PREWARM_DEBOUNCE_MS = 400;
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock() || !section || section->isBuilding() || !renderer.hasFrameBuffer() || !lastRenderCompleteMs ||
      millis() - lastRenderCompleteMs <= IDLE_PREWARM_DEBOUNCE_MS ||
      (idlePrewarmSpine == currentSpineIndex && idlePrewarmPage == section->currentPage) || hasPendingReaderInput() ||
      ESP.getFreeHeap() <= RENDER_MIN_FREE_HEAP || ESP.getMaxAllocHeap() <= BACKGROUND_BUILD_MIN_MAX_ALLOC)
    return;

  idlePrewarmSpine = currentSpineIndex;
  idlePrewarmPage = section->currentPage;
  const int nextPage = section->currentPage + 1;
  auto* fonts = renderer.getFontCacheManager();
  if (!fonts || nextPage >= static_cast<int>(section->pageCount)) return;
  if (const auto page = section->loadPage(nextPage)) {
    const auto started = millis();
    auto scope = fonts->createPrewarmScope();
    page->render(renderer, SETTINGS.getReaderFontId(), 0, 0);
    scope.endScanAndPrewarm();
    LOG_DBG("ERS", "Idle prewarm: page %d in %lums", nextPage, millis() - started);
  }
}

void EpubReaderActivity::resumePartialSectionWhenIdle() {
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock() || !section || section->isBuilding() || !section->isPartial() || buildViewportWidth == 0 ||
      partialRebuildStartFailed || bleturner::holdsHeap() ||
      section->currentPage + PARTIAL_REBUILD_START_MARGIN < static_cast<int>(section->pageCount) ||
      hasPendingReaderInput())
    return;

  const ReaderRenderSpec spec = effectiveRenderSpec(buildViewportWidth, buildViewportHeight, currentSpineIndex);
  if (!section->startBuild(spec) && !tryRenderRecovery()) {
    partialRebuildStartFailed = true;
    LOG_ERR("ERS", "Failed to start deferred partial extension build");
  }
}

void EpubReaderActivity::backgroundBuildTick() {
  RenderLock lock(RenderLock::Mode::Try);
  // Not under an open toolbar or panel: those repaint straight onto the page in the framebuffer.
  if (!lock.ownsLock() || overlay != Overlay::None || !backgroundBuildWanted()) return;
  // A button is down or a page turn is queued: the next loop frames act on it first.
  if (hasPendingReaderInput() || !buildTickHeapGate()) return;
  // A build step can lend the framebuffer (image probes), which hands it back white while the
  // panel still shows the page; redraw so nothing is later painted over the blank buffer.
  const uint32_t loansBefore = renderer.frameBufferLoanCount();
  const bool built = section->buildSomeMore(BACKGROUND_BUILD_PAGES_PER_TICK, &buttonContactClosed);
  if (renderer.frameBufferLoanCount() != loansBefore) {
    pageBufferStale = true;
    requestUpdate();
  }
  if (!built) {
    LOG_ERR("ERS", "Background section build failed");
    if (tryRenderRecovery()) return;
    backgroundBuildFailedSpine = currentSpineIndex;
    nextPageNumber = section->currentPage;
    section.reset();
    requestUpdate();
  } else if (section->isBuildComplete()) {
    const bool repositioned = applyDeferredReposition();
    const bool showSectionTime =
        SETTINGS.readerBarsEnabled && (SETTINGS.readerTopBar.contains(ReaderBarItem::TimeLeftSection) ||
                                       SETTINGS.readerBottomBar.contains(ReaderBarItem::TimeLeftSection));
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_TIME)
    const bool showChapterTime =
        SETTINGS.readerBarsEnabled && (SETTINGS.readerTopBar.contains(ReaderBarItem::TimeLeftChapter) ||
                                       SETTINGS.readerBottomBar.contains(ReaderBarItem::TimeLeftChapter));
    if (showChapterTime) requestUpdate();
#endif
    if (repositioned || (showSectionTime && readingStats.sectionTimeLeft(section->currentPage + 1, section->pageCount)))
      requestUpdate();
  }
}

void EpubReaderActivity::openBookDictionary() {
  BookReaderSettings settings;
  {
    RenderLock lock;
    settings = SETTINGS.captureBookReaderSettings();
  }
  auto picker = makeUniqueNoThrow<BookDictionarySelectActivity>(
      renderer, mappedInput, (settings.mask & ReaderPreferences::DICTIONARY_BIT) == 0, SETTINGS.dictionaryName);
  if (!picker) {
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
    if (!result.isCancelled) {
      if (const auto* selected = std::get_if<BookDictionaryResult>(&result.data)) {
        RenderLock lock;
        if (SETTINGS.setBookDictionary(selected->useGlobal ? nullptr : selected->name.c_str()))
          saveBookReaderSettingsLocked();
        else
          pendingBookSettingsSaveError.store(true);
      }
    }
    openReaderMenu();
  });
}

void EpubReaderActivity::openDictionaryWordSelect() {
  if (SETTINGS.dictionaryName[0] == '\0') {
    showDictionaryMessage = true;
    dictionaryMessageTime = millis();
    requestUpdate();
    return;
  }
  startClipSelection(-1, -1, ClipSelectionActivity::Mode::Lookup);
}

void EpubReaderActivity::startClipSelection(const int initialX, const int initialY,
                                            const ClipSelectionActivity::Mode mode) {
  RenderLock selectionLock;
  if (!section || !epub || section->currentPage < 0 || section->currentPage >= section->pageCount) return;

  const int pageNumber = section->currentPage;
  const uint16_t pageCount = section->pageCount;
  const uint16_t spineIndex = static_cast<uint16_t>(currentSpineIndex);
  std::vector<std::unique_ptr<Page>> pages;
  pages.reserve(CLIP_SELECTION_PAGE_WINDOW);
  for (int pageOffset = 0; pageOffset < CLIP_SELECTION_PAGE_WINDOW && pageNumber + pageOffset < pageCount;
       ++pageOffset) {
    auto page = section->loadPage(pageNumber + pageOffset);
    if (!page) break;
    if (pageOffset == 0 && initialX >= 0 && CLIPPINGS.hasClippings()) {
      const int clippingIndex = clippingAtPoint(*page, initialX, initialY);
      if (clippingIndex >= 0) {
        const bool removed = CLIPPINGS.removeClippingAt(static_cast<size_t>(clippingIndex));
        if (!removed) LOG_ERR("CLIP", "Failed to delete highlighted clipping %d", clippingIndex);
        clippingMessage = removed ? StrId::STR_CLIPPING_REMOVED : StrId::STR_CLIPPING_DELETE_FAILED;
        showClippingMessage = true;
        clippingMessageTime = millis();
        requestUpdate();
        return;
      }
    }
    pages.push_back(std::move(page));
  }
  if (pages.empty()) {
    LOG_ERR("CLIP", "Failed to load page %d for clipping selection", pageNumber);
    requestUpdate();
    return;
  }

  if (buildViewportWidth == 0 || buildViewportHeight == 0) {
    LOG_ERR("CLIP", "Cannot anchor clipping before the reader viewport is initialized");
    requestUpdate();
    return;
  }
  const uint32_t layoutSignature =
      readerRenderSpecSignature(effectiveRenderSpec(buildViewportWidth, buildViewportHeight, currentSpineIndex));

  const auto pageLayout = readerPageLayout();
  const int marginTop = pageLayout.top;
  const int marginLeft = pageLayout.left;

  std::string chapterTitle;
  const int tocIndex = epub->getTocIndexForSpineIndex(currentSpineIndex);
  if (tocIndex >= 0) chapterTitle = epub->getTocItem(tocIndex).title;
  std::string bookTitle = epub->getTitle();
  std::string author = epub->getAuthor();

  auto activity = makeUniqueNoThrow<ClipSelectionActivity>(renderer, mappedInput, std::move(pages), marginLeft,
                                                           marginTop, initialX, initialY, mode);
  if (!activity) {
    LOG_ERR("CLIP", "Failed to allocate clipping selection activity");
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(activity), [this, spineIndex, pageNumber, pageCount, layoutSignature,
                                               bookTitle = std::move(bookTitle), author = std::move(author),
                                               chapterTitle = std::move(chapterTitle)](const ActivityResult& result) {
    if (result.isCancelled) {
      requestUpdate();
      return;
    }
    const auto& clipping = std::get<ClippingResult>(result.data);
    const uint16_t startPage = static_cast<uint16_t>(pageNumber + clipping.startPageOffset);
    const uint16_t endPage = static_cast<uint16_t>(pageNumber + clipping.endPageOffset);
    // A queued selection redraw can reach the reader as soon as the selection closes.
    RenderLock resultLock;
    if (section && currentSpineIndex == spineIndex && endPage < section->pageCount) {
      section->currentPage = endPage;
      currentPageVisibleOffset = section->getVisibleTextOffsetForPage(endPage);
    }
    if (clipping.action == ClippingResult::Action::Bookmark) {
      addBookmark(resultLock);
      showBookmarkMessage = true;
      bookmarkMessageTime = millis();
      requestUpdate();
      return;
    }
    if (clipping.action == ClippingResult::Action::Lookup) {
      auto page = section ? section->loadPage(section->currentPage) : nullptr;
      if (!page) {
        LOG_ERR("CLIP", "Failed to load lookup page");
        requestUpdate();
        return;
      }
      const auto pageLayout = readerPageLayout();
      auto lookup = makeUniqueNoThrow<DictionaryWordSelectActivity>(
          renderer, mappedInput, std::move(page), pageLayout.left, pageLayout.top, clipping.text, epub->getCachePath());
      if (!lookup) {
        LOG_ERR("CLIP", "OOM: dictionary lookup activity");
        requestUpdate();
        return;
      }
      startActivityForResult(std::move(lookup), [this](const ActivityResult& result) {
        if (!result.isCancelled && !mappedInput.hasTouch()) openDictionaryWordSelect();
      });
      return;
    }
    const uint16_t paragraphIndex =
        section ? section->getParagraphIndexForPage(startPage).value_or(UINT16_MAX) : UINT16_MAX;
#if FREEINK_DEVICE_X4PRO
    const uint32_t storeStart = millis();
#endif
    const auto addResult = CLIPPINGS.addClipping(
        spineIndex, startPage, endPage, pageCount, clipping.startWordIndex, clipping.endWordIndex, clipping.wordCount,
        chapterTitle.c_str(), paragraphIndex, clipping.text, layoutSignature, clipping.startOffset, clipping.endOffset);
    showClippingMessage = addResult != ClippingStore::AddResult::Added;
    if (showClippingMessage) {
      clippingMessage = addResult == ClippingStore::AddResult::LimitReached ? StrId::STR_CLIPPING_LIMIT_REACHED
                                                                            : StrId::STR_CLIPPING_FAILED;
      clippingMessageTime = millis();
    } else {
#if FREEINK_DEVICE_X4PRO
      const uint32_t storeMs = static_cast<uint32_t>(millis()) - storeStart;
#endif
      resultLock.unlock();
#if FREEINK_DEVICE_X4PRO
      const uint32_t exportStart = millis();
#endif
      if (!ClippingsManager::saveClipping(bookTitle, author, chapterTitle, startPage + 1, clipping.text)) {
        RenderLock lock;
        showClippingMessage = true;
        clippingMessage = StrId::STR_CLIPPING_EXPORT_FAILED;
        clippingMessageTime = millis();
      }
#if FREEINK_DEVICE_X4PRO
      else {
        const uint32_t exportMs = static_cast<uint32_t>(millis()) - exportStart;
        RenderLock lock(RenderLock::Mode::Try);
        if (lock.ownsLock()) epubtiming::recorder.recordClipSave({storeMs, exportMs});
      }
#endif
    }
    requestUpdate();
  });
}

void EpubReaderActivity::openFootnoteSelect(const bool reopenMenuOnCancel) {
  if (!section || currentPageFootnotes.empty()) return;
  if (currentPageFootnotes.size() == 1) {
    navigateToHref(currentPageFootnotes[0].href, true);
    return;
  }

  auto page = section->loadPage(section->currentPage);
  if (!page) return;

  const auto pageLayout = readerPageLayout();
  auto selector = makeUniqueNoThrow<EpubReaderFootnoteSelectActivity>(renderer, mappedInput, std::move(page),
                                                                      pageLayout.left, pageLayout.top);
  if (!selector) {
    LOG_ERR("ERA", "OOM: EpubReaderFootnoteSelectActivity");
    return;
  }
  startActivityForResult(std::move(selector), [this, reopenMenuOnCancel](const ActivityResult& result) {
    if (result.isCancelled) {
      if (reopenMenuOnCancel) {
        openReaderMenu();
      } else {
        requestUpdate();
      }
      return;
    }
    const auto& footnoteResult = std::get<FootnoteResult>(result.data);
    navigateToHref(footnoteResult.href, true);
    requestUpdate();
  });
}

void EpubReaderActivity::openSavedView(const SavedItemKind kind) {
  std::unique_ptr<Activity> list;
  switch (kind) {
    case SavedItemKind::Bookmarks:
      list = makeUniqueNoThrow<EpubReaderBookmarksActivity>(renderer, mappedInput, epub, epub->getPath());
      break;
    case SavedItemKind::CrossInkBookmarks:
      list = makeUniqueNoThrow<CrossInkBookmarksActivity>(renderer, mappedInput, epub->getPath());
      break;
    case SavedItemKind::Clippings:
      if (!CLIPPINGS.hasClippings()) {
        resumeFromSavedView();
        return;
      }
      list = makeUniqueNoThrow<EpubReaderClippingListActivity>(renderer, mappedInput);
      break;
  }
  if (!list) {
    LOG_ERR("ERS", "OOM: saved content activity");
    resumeFromSavedView();
    return;
  }
  if (pendingSavedView) rememberBook();
  startActivityForResult(std::move(list), [this, kind](const ActivityResult& result) {
    if (kind != SavedItemKind::Clippings) {
      RenderLock lock(*this);
      loadCachedBookmarks();
    }
    if (!result.isCancelled) {
      if (const auto* progress = std::get_if<ProgressChangeResult>(&result.data)) {
        applyProgressChange(*progress);
      }
    }
    resumeFromSavedView();
  });
}

void EpubReaderActivity::resumeFromSavedView() {
  if (pendingSavedView) {
    RenderLock lock(*this);
    pendingSavedView.reset();
  }
  requestUpdate();
}

ReaderPageLayout EpubReaderActivity::readerPageLayout() const {
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  return makeReaderPageLayout(renderer.getScreenWidth(), renderer.getScreenHeight(), top, right, bottom, left,
                              SETTINGS.screenMargin, SETTINGS.screenMarginVertical,
                              UITheme::getReaderTopBarHeight(renderer),
                              UITheme::getReaderBottomBarHeight(renderer, automaticPageTurnActive),
                              SETTINGS.publisherPageNumbers ? publisherPageGutter(renderer) : 0);
}

void EpubReaderActivity::loop() {
  expireHomeButtonFeedback();
  if (handlePendingQuickAction()) return;
  if (loadFailurePopup.isActive()) {
    loadFailurePopup.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  if (!epub) {
    finish();
    return;
  }
  pollSettingsSaveWarning();

  rememberBookOnceRendered();

#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
  if (showQueuedCompletionPrompt()) return;
#endif

  // The radio stopped for a chapter build: once the render task has let go of the lock, that page
  // is on screen; once the build tick below has finished the chapter, no parser is left alive and
  // the radio may start again.
  if (radioReleasedForBuild.load()) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock() && !(section && section->isBuilding())) {
      radioReleasedForBuild = false;
      bleturner::afterPaint();
    }
  }

  // The remote linked, or failed to, after the status bar showed its note: paint the page again.
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock() && linkNoteTitle.repaint(bleturner::linkNote())) requestUpdate();
  }

  // Someone else turned the screen while this reader was stacked (the control
  // center's orientation tile). Reflow before the next render, or the page
  // would be drawn with a layout built for the previous frame size.
  if (appliedOrientation != SETTINGS.orientation) {
    applyOrientation(SETTINGS.orientation);
    requestUpdate();
    return;
  }

  const bool atEndOfBook = currentSpineIndex > 0 && currentSpineIndex >= epub->getSpineItemsCount();
  clearEndOfBookOptionsIfNeeded();

  if (SETTINGS.removeReadBooksFromRecents) {
    if (atEndOfBook && !recentsEntryRemoved) {
      recentsEntryRemoved = RECENT_BOOKS.removeByPath(epub->getPath());
    } else if (!atEndOfBook && recentsEntryRemoved) {
      RECENT_BOOKS.addBook(epub->getPath(), epub->getTitle(), epub->getAuthor(), epub->getThumbBmpPath());
      recentsEntryRemoved = false;
    }
  }

#if defined(CROSSPOINT_EXPERIMENTAL_DEFERRED_AUTOMATION)
  // The legacy exit move is not journaled and conflicts with deferred moves.
  pendingReadFolderMove = false;
#else
  if (atEndOfBook) {
    pendingReadFolderMove = SETTINGS.moveFinishedToReadFolder && !isInReadFolder(epub->getPath());
  } else {
    pendingReadFolderMove = false;
  }
#endif

  const auto touch =
      ReaderUtils::detectTouchPageTurn(renderer, mappedInput, ReaderUtils::isRtlBookLanguage(epub->getLanguage()));

  if (showBookmarkMessage && (millis() - bookmarkMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showBookmarkMessage = false;
    requestUpdate();
  }

  if (showDictionaryMessage && (millis() - dictionaryMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showDictionaryMessage = false;
    requestUpdate();
  }

  if (showFontDamagedMessage && (millis() - fontDamagedMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showFontDamagedMessage = false;
    requestUpdate();
  }
  if (showRenderRecoveryMessage &&
      (millis() - renderRecoveryMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showRenderRecoveryMessage = false;
    requestUpdate();
  }

  // The toolbar reader menu owns all input while shown, ahead of the automatic page turn
  // below: the More panel's rate popup switches automatic turning on and leaves the panel
  // open, so the timer must neither flip the page under it nor eat the panel's next
  // Confirm/Back release.
  if (overlay != Overlay::None) {
    shortcutTracker.reset();
    if (usesToolbarMenu()) {
      // Hold the interval at zero elapsed so closing the panel starts a fresh one.
      lastPageTurnTime = millis();
      handleOverlayInput();
      return;
    }
    // The style was switched off while an overlay was up (Settings reached via
    // the More panel); fall back to the clean page.
    mappedInput.resetHomeButtonInput();
    overlay = Overlay::None;
    discardOverlayPage();
    requestUpdate();
    return;
  }

  if (!atEndOfBook && !endOfBookMenuActive() &&
      handleStatusBarTap(UITheme::getReaderTopBarHeight(renderer),
                         UITheme::getReaderBottomBarHeight(renderer, automaticPageTurnActive), -5))
    return;

  int selectionX = 0;
  int selectionY = 0;
  if (!atEndOfBook && SETTINGS.touchReaderControls && mappedInput.wasScreenLongPress(selectionX, selectionY)) {
    automaticPageTurnActive = false;
    pendingManualTurn = 0;
    startClipSelection(selectionX, selectionY);
    return;
  }

  switch (mappedInput.homeButtonAction()) {
    case HomeButtonAction::ReaderMenu:
    case HomeButtonAction::Bookmark:
    case HomeButtonAction::Sync:
    case HomeButtonAction::Dictionary:
    case HomeButtonAction::Footnotes:
    case HomeButtonAction::CreateClipping:
    case HomeButtonAction::FileBrowser:
    case HomeButtonAction::Library:
    case HomeButtonAction::SavedItems:
    case HomeButtonAction::FileTransfer:
    case HomeButtonAction::ReadingStatistics:
    case HomeButtonAction::PreviousPage:
    case HomeButtonAction::Screenshot:
    case HomeButtonAction::ToggleNight:
    case HomeButtonAction::ToggleTouch:
    case HomeButtonAction::ToggleTilt:
    case HomeButtonAction::Sleep:
    case HomeButtonAction::ToggleCompletion:
    case HomeButtonAction::TogglePageGestures:
    case HomeButtonAction::JoinNetwork:
    case HomeButtonAction::CreateHotspot:
    case HomeButtonAction::CalibreWireless:
    case HomeButtonAction::HomeReader:
    case HomeButtonAction::RotateHalfTurn:
    case HomeButtonAction::CycleAutoTurn:
    case HomeButtonAction::ToggleGuideDots:
    case HomeButtonAction::ToggleFocus:
    case HomeButtonAction::ToggleHomeButton:
    case HomeButtonAction::SelectChapter:
    case HomeButtonAction::CycleFontFamily:
      automaticPageTurnActive = false;
      break;
    default:
      break;
  }

  if (automaticPageTurnActive) {
    const bool touchStopsAutoTurn = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
        mappedInput.wasReleased(MappedInputManager::Button::Back) || touchStopsAutoTurn) {
      automaticPageTurnActive = false;
      if (touchStopsAutoTurn) haptic_feedback::touchAction();
      requestUpdate();
      return;
    }

    if (!section) {
      requestUpdate();
      return;
    }

    if (RenderLock::peek()) {
      lastPageTurnTime = millis();
      return;
    }

    if ((millis() - lastPageTurnTime) >= pageTurnDuration) {
      const bool succeeded = pageTurn(true);
      notePageTurn(true, succeeded);
      requestUpdate();
      return;
    }
  }

  if (showClippingMessage && (millis() - clippingMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showClippingMessage = false;
    requestUpdate();
  }

  // While the end-of-book suggestion menu is up it owns Confirm/Back/navigation, so it
  // gets this tick's input first and the long-press shortcuts below stay inert behind it
  // -- a hold there must not drop a bookmark onto the suggestion screen or paint the
  // dictionary word picker over it. Anything the menu does not handle (long-press Back to
  // the file browser, say) still falls through to the regular handlers.
  if (handleEndOfBookMenu()) {
    return;
  }
  const bool endOfBookMenuOpen = endOfBookMenuActive();
  if (!endOfBookMenuOpen && handleHomeReaderShortcut()) return;
  if (!endOfBookMenuOpen && handleReaderShortcutInput()) return;
  if (endOfBookMenuOpen) shortcutTracker.reset();

  const unsigned long confirmHoldMs = confirmLongPressThreshold();
  // wasLongPressed() suppresses the release that follows it, so leave it unpolled while
  // the end-of-book menu owns Confirm -- otherwise the menu never sees that release.
  const bool confirmLongPressed = SETTINGS.confirmHoldAction == 0 && !endOfBookMenuOpen && confirmHoldMs != 0 &&
                                  mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, confirmHoldMs);
  const bool confirmReleased = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  if (confirmLongPressed) {
    switch (SETTINGS.longPressMenuFunction) {
      case CrossPointSettings::LP_MENU_QUICK_ACTIONS:
        handleReaderShortcut(readershortcuts::Action::QuickActions);
        return;
      case CrossPointSettings::LP_MENU_BOOKMARK:
        addBookmark();
        showBookmarkMessage = true;
        bookmarkMessageTime = millis();
        requestUpdate();
        break;
      case CrossPointSettings::LP_MENU_KOSYNC:
        if (launchKOReaderSync()) {
          return;
        }
        break;
      case CrossPointSettings::LP_MENU_DICTIONARY:
        openDictionaryWordSelect();
        return;
      case CrossPointSettings::LP_MENU_CREATE_CLIPPING:
        startClipSelection();
        return;
      case CrossPointSettings::LP_MENU_FOOTNOTES:
        if (footnoteDepth > 0) {
          restoreSavedPosition();
        } else {
          openFootnoteSelect(false);
        }
        return;
      case CrossPointSettings::LP_MENU_READER_MENU:
      case CrossPointSettings::LP_MENU_DISABLED:
      default:
        break;
    }
  }

  if (!endOfBookMenuOpen) {
    switch (mappedInput.homeButtonAction()) {
      case HomeButtonAction::Bookmark:
        if (!showBookmarkMessage) {
          addBookmark();
          showBookmarkMessage = true;
          bookmarkMessageTime = millis();
          requestUpdate();
        }
        return;
      case HomeButtonAction::Sync:
        launchKOReaderSync();
        return;
      case HomeButtonAction::Dictionary:
        if (!showDictionaryMessage) openDictionaryWordSelect();
        return;
      case HomeButtonAction::CreateClipping:
        startClipSelection();
        return;
      case HomeButtonAction::ReaderMenu:
        if (usesToolbarMenu() && section)
          openOverlay(Overlay::Toolbar);
        else
          openReaderMenu();
        return;
      default:
        break;
    }
  }

  // Link taps take priority over the reader-menu and page-turn zones.
  if (!atEndOfBook && !currentPageLinks.empty() && SETTINGS.touchReaderControls && mappedInput.hasTouch()) {
    int touchX = 0;
    int touchY = 0;
    if (mappedInput.wasScreenTapped(touchX, touchY)) {
      const auto* link = EpubReaderUtils::linkAtPoint(currentPageLinks, touchX, touchY, currentPageLinkMarginLeft,
                                                      currentPageLinkMarginTop);
      if (link) {
        navigateToHref(link->href, true);
        haptic_feedback::touchAction();
        return;
      }
    }
  }

  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
  if (confirmReleased || touchMenu) {
    if (touchMenu) haptic_feedback::touchAction();
    // Toolbar style: the page is on screen and in the framebuffer, so paint the
    // toolbar over it (one refresh) instead of pushing a full-screen menu.
    if (usesToolbarMenu() && section) {
      pendingManualTurn = 0;
      openOverlay(Overlay::Toolbar);
    } else {
      openReaderMenu();
    }
    return;  // no build step before the menu shows
  }

  if (footnoteDepth > 0 && !mappedInput.wasBackGesture() && mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() < ReaderUtils::GO_BACK_OR_HOME_MS) {
    restoreSavedPosition();
    return;
  }

  if (handleBackNavigation()) {
    return;
  }

  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::CREATE_CLIPPING &&
      mappedInput.wasReleased(MappedInputManager::Button::Power) &&
      !mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    startClipSelection();
    return;
  }

  if ((!endOfBookMenuOpen && mappedInput.homeButtonAction() == HomeButtonAction::Footnotes) ||
      (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FOOTNOTES &&
       mappedInput.wasReleased(MappedInputManager::Button::Power) &&
       !mappedInput.wasReleased(MappedInputManager::Button::Down))) {
    if (footnoteDepth > 0) {
      restoreSavedPosition();
    } else {
      openFootnoteSelect(false);
    }
    return;
  }

  constexpr unsigned long kMinManualTurnGapMs = 200;
  const bool turnGuardActive = RenderLock::peek() || (millis() - lastPageTurnTime) < kMinManualTurnGapMs;
  if (pendingManualTurn != 0 && !turnGuardActive) {
    if (!section) {
      pendingManualTurn = 0;
      return;
    }
    const bool forward = pendingManualTurn > 0;
    pendingManualTurn = 0;
    const bool succeeded = pageTurn(forward);
    notePageTurn(forward, succeeded);
    if (succeeded && pendingManualTurnTouch) haptic_feedback::touchAction();
    pendingManualTurnTouch = false;
    requestUpdate();
    return;
  }

  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput, !customSideShortcuts());
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) {
    // Use this quiet frame for font prewarming and chapter indexing.
    if (!atEndOfBook) {
      resumePartialSectionWhenIdle();
      prewarmNextPageWhenIdle();
    }
    backgroundBuildTick();
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_PREFETCH)
    armChapterPrefetch();
#endif
    return;
  }

  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) {
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Power) &&
      mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    return;
  }

  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool longPress = !fromTilt && heldMs >= ReaderUtils::SKIP_HOLD_MS;
  if (longPress && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP) {
    const bool succeeded = skipPages(nextTriggered ? 1 : -1);
    notePageTurn(false, succeeded);
    if (succeeded && (touch.prev || touch.next)) haptic_feedback::touchAction(true);
    requestUpdate();
    return;
  }

  if (longPress && SETTINGS.longPressButtonBehavior == SETTINGS.ORIENTATION_CHANGE) {
    const uint8_t newOrientation =
        nextTriggered ? (SETTINGS.orientation - 1 + SETTINGS.ORIENTATION_COUNT) % SETTINGS.ORIENTATION_COUNT
                      : (SETTINGS.orientation + 1) % SETTINGS.ORIENTATION_COUNT;
    applyOrientation(newOrientation);
    if (touch.prev || touch.next) haptic_feedback::touchAction(true);
    requestUpdate();
    return;
  }

  if (!section) {
    requestUpdate();
    return;
  }

  if (turnGuardActive) {
    pendingManualTurn = prevTriggered ? -1 : 1;
    pendingManualTurnTouch = touch.prev || touch.next;
    return;
  }

  const bool succeeded = pageTurn(!prevTriggered);
  notePageTurn(!prevTriggered, succeeded);
  if (succeeded && (touch.prev || touch.next)) haptic_feedback::touchAction();
  requestUpdate();
}

void EpubReaderActivity::jumpToStablePage(uint32_t page) {
  {
    RenderLock lock;
    if (!epub) return;
    const auto target = epub->getReferencePages().target(page);
    if (!target) return;
    clearDeferredReposition();
    pendingPageJump.reset();
    pendingAnchor.clear();
    pendingManualTurn = 0;
    currentSpineIndex = target->spineIndex;
    nextPageNumber = 0;
    pendingReferenceJump = target;
    section.reset();
  }
  requestUpdate();
}

void EpubReaderActivity::jumpToPercent(int basisPoints) {
  {
    RenderLock lock;
    if (!epub) return;
    const auto target = epub->readerPercentTarget(basisPoints);
    if (!target) return;
    clearDeferredReposition();
    pendingPageJump.reset();
    pendingAnchor.clear();
    pendingManualTurn = 0;
    currentSpineIndex = target->spineIndex;
    pendingSpineProgress = target->fraction;
    nextPageNumber = 0;
    pendingPercentJump = true;
    section.reset();
  }
  requestUpdate();
}

void EpubReaderActivity::applyProgressChange(const ProgressChangeResult& sync) {
  if (sync.hasChapterProgress) {
    if (sync.spineIndex < 0 || sync.spineIndex >= epub->getSpineItemsCount() || !std::isfinite(sync.chapterProgress) ||
        sync.chapterProgress < 0 || sync.chapterProgress > 1)
      return;
    RenderLock lock;
    clearDeferredReposition();
    currentSpineIndex = sync.spineIndex;
    nextPageNumber = 0;
    pendingPercentJump = true;
    pendingSpineProgress = sync.chapterProgress;
    pendingPageJump.reset();
    pendingAnchor.clear();
    pendingManualTurn = 0;
    if (sync.paragraphIndex != UINT16_MAX) pendingParagraphJump = sync.paragraphIndex;
    section.reset();
    requestUpdate();
    return;
  }
  if (sync.hasVisibleTextOffset && sync.spineIndex >= 0 && sync.spineIndex < epub->getSpineItemsCount()) {
    RenderLock lock;
    clearDeferredReposition();
    const auto page = section && currentSpineIndex == sync.spineIndex
                          ? section->getPageForVisibleTextOffset(sync.visibleTextOffset)
                          : std::nullopt;
    if (page) {
      section->currentPage = *page;
    } else {
      currentSpineIndex = sync.spineIndex;
      pendingOffsetJump = sync.visibleTextOffset;
      nextPageNumber = std::max(0, sync.page);
      section.reset();
    }
    requestUpdate();
    return;
  }

  int targetSpineIndex = sync.spineIndex;
  int targetPage = sync.page;
  const bool pageHintForCurrentSpine =
      sync.totalPages > 0 && currentSpineIndex == sync.spineIndex && sync.page >= 0 && sync.page < sync.totalPages;
  int activeTotalPages = section ? section->estimatedTotalPages() : 0;
  if (!section && pendingSavedView == SavedItemKind::Bookmarks && sync.hasSavedProgress && pageHintForCurrentSpine &&
      appliedOrientation == SETTINGS.orientation && currentSpineIndex >= 0 &&
      currentSpineIndex < epub->getSpineItemsCount()) {
    // A legacy bookmark may only have a chapter-wide XPath. Check the exact
    // page hint against the current layout before falling back to that XPath.
    RenderLock lock(*this);
    const auto layout = readerPageLayout();
    Section cached(epub, currentSpineIndex, renderer);
    if (cached.loadSectionFile(effectiveRenderSpec(layout.width, layout.height, currentSpineIndex)) &&
        !cached.isPartial()) {
      activeTotalPages = cached.pageCount;
    }
  }
  const bool cachedPageMatchesActiveSection = pageHintForCurrentSpine && activeTotalPages == sync.totalPages;

  if (!cachedPageMatchesActiveSection && sync.hasSavedProgress) {
    const int totalPages = section ? section->estimatedTotalPages() : cachedChapterTotalPageCount;
    CrossPointPosition fallback =
        ProgressMapper::toCrossPoint(epub, {sync.xpath, sync.percentage}, renderer, currentSpineIndex, totalPages);
    targetSpineIndex = fallback.spineIndex;
    targetPage = fallback.pageNumber;
  }

  RenderLock lock;
  clearDeferredReposition();

  if (currentSpineIndex != targetSpineIndex) {
    currentSpineIndex = targetSpineIndex;
    nextPageNumber = targetPage;
    section.reset();
  } else if (section && section->currentPage != targetPage) {
    const int clampedTargetPage = std::max(0, targetPage);
    section->currentPage = clampedTargetPage;
  } else if (!section) {
    nextPageNumber = targetPage;
  }
  requestUpdate();
}

int EpubReaderActivity::currentTocIndex() const {
  if (!epub) return 0;
  if (section) return std::max(0, section->getTocIndexForPage(section->currentPage));
  // Child screens may have released the section; its saved anchor map remains readable.
  Section cachedSection(epub, currentSpineIndex, renderer);
  return std::max(0, cachedSection.getTocIndexForPage(nextPageNumber));
}

void EpubReaderActivity::openChapterSelection(bool returnToMenu) {
  int tocIndex;
  // Release the section while the chapter list is up (mirrors the
  // TEXT_SETTINGS path): picking a chapter resets it anyway, and its
  // tens-of-KB footprint is the difference between the chapter list
  // holding its CJK glyph arena (RAM-only repaints) and re-reading
  // glyphs from SD on every row step. Cancel restores via the same
  // cached-position rebuild TEXT_SETTINGS uses.
  {
    RenderLock lock;
    tocIndex = currentTocIndex();
    if (section) {
      rememberCurrentContentOffset();
      cachedSpineIndex = currentSpineIndex;
      cachedChapterTotalPageCount = section->pageCount;
      nextPageNumber = section->currentPage;
    }
  }
  auto picker = makeUniqueNoThrow<EpubReaderChapterSelectionActivity>(renderer, mappedInput, epub, tocIndex);
  if (!picker) {
    LOG_ERR("ERS", "OOM: chapter picker");
    if (returnToMenu) openReaderMenu();
    return;
  }
  {
    RenderLock lock;
    section.reset();
  }
  startActivityForResult(std::move(picker), [this, returnToMenu](const ActivityResult& result) {
    if (result.isCancelled) {
      if (returnToMenu)
        openReaderMenu();
      else
        requestUpdate();
      return;
    }
    const auto& chapterResult = std::get<ChapterResult>(result.data);
    RenderLock lock;
    clearDeferredReposition();
    currentSpineIndex = chapterResult.spineIndex;
    pendingAnchor = chapterResult.anchor;
    nextPageNumber = 0;
    section.reset();
    requestUpdate();
  });
}

void EpubReaderActivity::confirmBookmarkClear(bool retry) {
  if (!epub) return;
  auto prompt = makeUniqueNoThrow<ConfirmationActivity>(
      renderer, mappedInput, retry ? tr(STR_BOOKMARK_CLEAR_FAILED) : tr(STR_DELETE_BOOKMARKS),
      retry ? tr(STR_BOOKMARK_CLEAR_RETRY_BODY) : tr(STR_DELETE_BOOKMARKS_BODY), tr(STR_CANCEL),
      retry ? tr(STR_RETRY) : tr(STR_DELETE));
  if (!prompt) {
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(prompt), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      openReaderMenu();
      return;
    }
    bool cleared = false;
    {
      RenderLock lock;
      cleared = BookmarkFile::clearForBook(bookPath);
      if (cleared) {
        cachedBookmarks.clear();
        cachedBookmarksReadable = true;
        updateBookmarkFlag();
      } else {
        loadCachedBookmarks();
      }
    }
    if (cleared)
      requestUpdate();
    else
      confirmBookmarkClear(true);
  });
}

void EpubReaderActivity::confirmCacheReset() {
  if (!epub) return;
  const bool inLink = footnoteDepth > 0;
  auto prompt =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_CACHE),
                                              inLink ? tr(STR_CACHE_RETURN_FROM_LINK) : tr(STR_EPUB_CLEAR_CACHE_BODY),
                                              tr(STR_CANCEL), inLink ? tr(STR_OK_BUTTON) : tr(STR_DELETE));
  if (!prompt) {
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(prompt), [this, inLink](const ActivityResult& result) {
    if (inLink) {
      requestUpdate();
      return;
    }
    if (result.isCancelled) {
      openReaderMenu();
      return;
    }
    auto clear = makeUniqueNoThrow<ClearCacheActivity>(renderer, mappedInput, bookPath, epub->getCachePath());
    if (!clear) {
      requestUpdate();
      return;
    }
    // Replacement runs reader exit hooks and destroys every open cache owner first.
    activityManager.replaceActivity(std::move(clear));
  });
}

void EpubReaderActivity::onReaderMenuConfirm(EpubReaderMenuActivity::MenuAction action) {
  auto progressChangeResultHandler = [this](const ActivityResult& result) {
    {
      RenderLock lock(*this);
      loadCachedBookmarks();
    }
    if (result.isCancelled) {
      openReaderMenu();
    } else {
      const auto& sync = std::get<ProgressChangeResult>(result.data);

      applyProgressChange(sync);
    }
  };

  switch (action) {
    case EpubReaderMenuActivity::MenuAction::TOGGLE_COMPLETION: {
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
      bool completed = false;
      bool known = false;
      {
        RenderLock lock;
        known = readingStats.completionStatus(completed);
      }
#if defined(CROSSPOINT_EXPERIMENTAL_DEFERRED_AUTOMATION)
      if (known)
#else
      if (known && (completed || !SETTINGS.moveFinishedToReadFolder || isInReadFolder(bookPath)))
#endif
        handleCompletionAttempt(false, !completed);
#endif
      break;
    }
    case EpubReaderMenuActivity::MenuAction::SELECT_CHAPTER:
      openChapterSelection(true);
      break;
    case EpubReaderMenuActivity::MenuAction::FOOTNOTES: {
      openFootnoteSelect(true);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::RESET_BOOK_SETTINGS:
      resetBookReaderSettings();
      break;
    case EpubReaderMenuActivity::MenuAction::INDEXING_METHOD: {
      static constexpr StrId choices[] = {StrId::STR_INDEXING_INCREMENTAL, StrId::STR_INDEXING_FULL_SECTION};
      auto picker = makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_INDEXING_METHOD, choices,
                                                             SETTINGS.indexingMethod);
      if (!picker) {
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        const auto* selected = std::get_if<MenuResult>(&result.data);
        if (!result.isCancelled && selected && selected->action >= 0 &&
            selected->action < CrossPointSettings::INDEXING_METHOD_COUNT) {
          RenderLock lock;
          SETTINGS.indexingMethod = static_cast<uint8_t>(selected->action);
          saveBookReaderSettingsLocked();
        }
        openReaderMenu();
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::RENDER_MODE: {
      static constexpr StrId choices[] = {StrId::STR_RENDER_DEFAULT, StrId::STR_RENDER_BALANCED,
                                          StrId::STR_RENDER_LIGHT};
      auto picker = makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_EPUB_RENDER_MODE,
                                                             choices, SETTINGS.epubRenderMode);
      if (!picker) {
        LOG_ERR("ERS", "Could not allocate rendering-mode picker");
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        if (!result.isCancelled) {
          const int selected = std::get<MenuResult>(result.data).action;
          if (selected >= 0 && selected < EPUB_RENDER_MODE_COUNT && selected != SETTINGS.epubRenderMode) {
            {
              RenderLock lock;
              SETTINGS.epubRenderMode = static_cast<uint8_t>(selected);
            }
            applyReaderTextSettings();
          }
        }
        openReaderMenu();
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::TEXT_SETTINGS:
    case EpubReaderMenuActivity::MenuAction::FONT_SIZE:
    case EpubReaderMenuActivity::MenuAction::LAYOUT_SETTINGS:
    case EpubReaderMenuActivity::MenuAction::STYLE_SETTINGS: {
      const auto initialTab =
          action == EpubReaderMenuActivity::MenuAction::FONT_SIZE         ? TextSettingsActivity::Tab::Size
          : action == EpubReaderMenuActivity::MenuAction::LAYOUT_SETTINGS ? TextSettingsActivity::Tab::Layout
          : action == EpubReaderMenuActivity::MenuAction::STYLE_SETTINGS  ? TextSettingsActivity::Tab::Style
                                                                          : TextSettingsActivity::Tab::Family;
      auto textSettings =
          makeUniqueNoThrow<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(), initialTab);
      if (!textSettings) {
        LOG_ERR("ERS", "Could not allocate text settings");
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(textSettings), [this](const ActivityResult&) {
        {
          RenderLock lock;
          if (section) {
            rememberCurrentContentOffset();
            cachedSpineIndex = currentSpineIndex;
            cachedChapterTotalPageCount = section->pageCount;
            nextPageNumber = section->currentPage;
          }
          section.reset();
        }
        saveBookReaderSettings();
        openReaderMenu();
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::LINE_SPACING:
    case EpubReaderMenuActivity::MenuAction::WORD_SPACING:
    case EpubReaderMenuActivity::MenuAction::CHARACTER_SPACING:
    case EpubReaderMenuActivity::MenuAction::TEXT_AA:
    case EpubReaderMenuActivity::MenuAction::GUIDE_DOTS:
    case EpubReaderMenuActivity::MenuAction::FOCUS_READING:
    case EpubReaderMenuActivity::MenuAction::SCREEN_MARGIN:
    case EpubReaderMenuActivity::MenuAction::VERTICAL_MARGIN:
    case EpubReaderMenuActivity::MenuAction::ALIGNMENT:
    case EpubReaderMenuActivity::MenuAction::HYPHENATION:
    case EpubReaderMenuActivity::MenuAction::PARAGRAPH_SPACING:
    case EpubReaderMenuActivity::MenuAction::PARAGRAPH_INDENT:
    case EpubReaderMenuActivity::MenuAction::INDENT_STYLE:
    case EpubReaderMenuActivity::MenuAction::EMBEDDED_STYLE:
    case EpubReaderMenuActivity::MenuAction::IMAGES:
    case EpubReaderMenuActivity::MenuAction::BLUETOOTH:
    case EpubReaderMenuActivity::MenuAction::NIGHT_MODE:
      // Handled in-place by EpubReaderMenuActivity so its On/Off value updates
      // without closing the menu.
      break;
    case EpubReaderMenuActivity::MenuAction::FRONTLIGHT:
      // Handled in-place by EpubReaderMenuActivity using the live frontlight HAL.
      break;
    case EpubReaderMenuActivity::MenuAction::AUTO_TURN_INTERVAL:
      openAutoTurnIntervalPicker();
      break;
    case EpubReaderMenuActivity::MenuAction::GO_TO_STABLE_PAGE: {
      uint32_t page = 0, count = 0;
      {
        RenderLock lock;
        if (!epub) break;
        const auto& map = epub->getReferencePages();
        map.resolve(currentSpineIndex, chapterPosition().chapterFraction(), page, count);
        count = map.pageCount();
      }
      if (!count) break;
      auto picker = makeUniqueNoThrow<EpubReaderPercentSelectionActivity>(renderer, mappedInput, page, count);
      if (!picker) {
        requestUpdate();
        break;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        if (result.isCancelled)
          openReaderMenu();
        else
          jumpToStablePage(std::get<PageResult>(result.data).page);
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::GO_TO_PERCENT: {
      PercentResult initial;
      {
        RenderLock lock;
        initial.basisPoints = static_cast<int>(bookFractionFor(chapterPosition()) * 10000.0f + 0.5f);
      }
      auto picker = makeUniqueNoThrow<EpubReaderPercentSelectionActivity>(renderer, mappedInput, initial);
      if (!picker) {
        requestUpdate();
        break;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        if (result.isCancelled) {
          openReaderMenu();
        } else {
          jumpToPercent(std::get<PercentResult>(result.data).basisPoints);
        }
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::WORD_HOLD_ACTION: {
      static constexpr StrId choices[] = {StrId::STR_LOOKUP, StrId::STR_CLIP, StrId::STR_ASK_EVERY_TIME,
                                          StrId::STR_USE_GLOBAL_SETTING};
      int current;
      {
        RenderLock lock;
        const auto book = SETTINGS.captureBookReaderSettings();
        current = (book.mask & ReaderPreferences::WORD_HOLD_BIT) ? book.preferences.wordHoldAction
                                                                 : static_cast<int>(wordhold::UseGlobal);
      }
      auto picker = makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_WORD_HOLD_ACTION,
                                                             choices, current);
      if (!picker) {
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        const auto* selected = std::get_if<MenuResult>(&result.data);
        if (!result.isCancelled && selected && selected->action >= 0 && selected->action <= wordhold::UseGlobal) {
          RenderLock lock;
          if (SETTINGS.setBookWordHold(static_cast<uint8_t>(selected->action)))
            saveBookReaderSettingsLocked();
          else
            pendingBookSettingsSaveError.store(true);
        }
        openReaderMenu();
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::LOOKUP_HISTORY: {
      if (!epub) break;
      auto history =
          makeUniqueNoThrow<LookupHistoryActivity>(renderer, mappedInput, epub->getCachePath(), epub->getPath());
      if (history)
        startActivityForResult(std::move(history), {});
      else {
        LOG_ERR("LH", "Cannot allocate history activity");
        openReaderMenu();
      }
      break;
    }
    case EpubReaderMenuActivity::MenuAction::DICTIONARY_FONT:
    case EpubReaderMenuActivity::MenuAction::DICTIONARY_FONT_SIZE: {
      auto picker = makeUniqueNoThrow<BookDictionaryFontSelectActivity>(
          renderer, mappedInput, action == EpubReaderMenuActivity::MenuAction::DICTIONARY_FONT_SIZE);
      if (!picker) {
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        if (!result.isCancelled) {
          if (const auto* selected = std::get_if<BookDictionaryFontResult>(&result.data)) {
            RenderLock lock;
            if (SETTINGS.setBookDictionaryFont(selected->family.empty() ? nullptr : selected->family.c_str(),
                                               selected->size)) {
              bookPreferences.dictionaryFontEdited();
              saveBookReaderSettingsLocked();
            } else {
              pendingBookSettingsSaveError.store(true);
            }
          }
        }
        openReaderMenu();
      });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::BOOK_DICTIONARY:
      openBookDictionary();
      break;
    case EpubReaderMenuActivity::MenuAction::DICTIONARY: {
      openDictionaryWordSelect();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::READING_STATISTICS: {
      handleReaderShortcut(readershortcuts::Action::ReadingStatistics);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::TRACK_BOOK_STATS:
      openReadingStatistics(true);
      break;
    case EpubReaderMenuActivity::MenuAction::RESET_BOOK_STATS:
#if defined(CROSSPOINT_EXPERIMENTAL_STATS_RESTORE)
      confirmStatisticsReset();
#endif
      break;
    case EpubReaderMenuActivity::MenuAction::RESET_READING_PACE:
#if defined(CROSSPOINT_EXPERIMENTAL_STATS_RESTORE)
      confirmStatisticsReset(StatisticsResetPrompt::Confirm, statsbackup::BookResetScope::ReadingPace);
#endif
      break;
    case EpubReaderMenuActivity::MenuAction::CONTROLS: {
      if (auto screen = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingsSection::Controls)) {
        startActivityForResult(std::move(screen), [this](const ActivityResult&) { openReaderMenu(); });
      } else {
        LOG_ERR("ERS", "OOM: controls settings");
        openReaderMenu();
      }
      break;
    }
    case EpubReaderMenuActivity::MenuAction::HOME_BUTTON: {
      if (auto screen = makeUniqueNoThrow<HomeButtonSettingsActivity>(renderer, mappedInput)) {
        startActivityForResult(std::move(screen), [this](const ActivityResult&) { requestUpdate(); });
      } else {
        LOG_ERR("ERS", "OOM: Home button settings");
        requestUpdate();
      }
      break;
    }
    case EpubReaderMenuActivity::MenuAction::READER_BARS: {
      // Link returns use old-layout page indices. Keep them intact until the
      // user has returned, before offering a setting that can repaginate.
      if (footnoteDepth > 0) {
        if (auto warning = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_READER_BARS),
                                                                   tr(STR_BAR_RETURN_FROM_LINK), tr(STR_BACK),
                                                                   tr(STR_OK_BUTTON))) {
          startActivityForResult(std::move(warning), [this](const ActivityResult&) { requestUpdate(); });
        } else {
          LOG_ERR("ERS", "OOM: bar settings notice");
          requestUpdate();
        }
        break;
      }
      if (auto screen = makeUniqueNoThrow<ReaderBarsSettingsActivity>(renderer, mappedInput)) {
        startActivityForResult(std::move(screen), [this](const ActivityResult&) {
          {
            RenderLock lock;
            if (section) {
              rememberCurrentContentOffset();
              cachedSpineIndex = currentSpineIndex;
              cachedChapterTotalPageCount = section->pageCount;
              nextPageNumber = section->currentPage;
            }
            section.reset();
          }
          requestUpdate();
        });
      } else {
        LOG_ERR("ERS", "OOM: reader bar settings");
        requestUpdate();
      }
      break;
    }
    case EpubReaderMenuActivity::MenuAction::DISPLAY_QR: {
      if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
        std::string fullText = section->getTextFromSectionFile();
        if (!fullText.empty()) {
          startActivityForResult(std::make_unique<QrDisplayActivity>(renderer, mappedInput, fullText),
                                 [this](const ActivityResult&) { openReaderMenu(); });
          break;
        }
      }
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::QUICK_ACTIONS: {
      handleReaderShortcut(readershortcuts::Action::QuickActions);
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::FILE_TRANSFER: {
      handleReaderShortcut(readershortcuts::Action::FileTransfer);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::FILE_BROWSER: {
      handleReaderShortcut(readershortcuts::Action::FileBrowser);
      // A failed allocation leaves the reader active; repaint after the menu closes.
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::LIBRARY: {
      handleReaderShortcut(readershortcuts::Action::Library);
      // Library allocation may fail; keep the current reader visible.
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::SAVED_ITEMS: {
      activityManager.goToSavedItems();
      // A failed allocation leaves the reader active; repaint after the menu closes.
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::GO_HOME: {
      onGoHome();
      return;
    }
    case EpubReaderMenuActivity::MenuAction::DELETE_CACHE:
      confirmCacheReset();
      break;
    case EpubReaderMenuActivity::MenuAction::SCREENSHOT: {
      {
        RenderLock lock;
        pendingScreenshot = true;
      }
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::SYNC: {
      launchKOReaderSync();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::BOOKMARKS: {
      startActivityForResult(
          std::make_unique<EpubReaderBookmarksActivity>(renderer, mappedInput, epub, epub->getPath()),
          progressChangeResultHandler);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::SAVE_CLIPPING: {
      startClipSelection();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::VIEW_CLIPPINGS: {
      openSavedView(SavedItemKind::Clippings);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::DELETE_BOOKMARKS:
      confirmBookmarkClear();
      break;
    case EpubReaderMenuActivity::MenuAction::TOGGLE_BOOKMARK: {
      addBookmark();
      break;
    }
  }
}

unsigned long EpubReaderActivity::confirmLongPressThreshold() const {
  // The setting is hidden on these boards, so a stale stored value must not act.
  if (BoardConfig::hasTouch()) return 0;
  switch (SETTINGS.longPressMenuFunction) {
    case CrossPointSettings::LP_MENU_QUICK_ACTIONS:
    case CrossPointSettings::LP_MENU_BOOKMARK:
    case CrossPointSettings::LP_MENU_DICTIONARY:
    case CrossPointSettings::LP_MENU_CREATE_CLIPPING:
    case CrossPointSettings::LP_MENU_FOOTNOTES:
      return ReaderUtils::BOOKMARK_HOLD_MS;
    case CrossPointSettings::LP_MENU_KOSYNC:
      return KOREADER_STORE.hasCredentials() ? ReaderUtils::GO_HOME_MS : 0;
    case CrossPointSettings::LP_MENU_READER_MENU:
    case CrossPointSettings::LP_MENU_DISABLED:
    default:
      return 0;
  }
}

bool EpubReaderActivity::launchKOReaderSync() {
  flushReaderSession();

  // Without a KOReader server the sync activity only brings the device online
  // and drains that outbox; a failed join exits back to the reader with the
  // events still queued.
  if (!KOREADER_STORE.hasCredentials()) {
    activityManager.replaceActivity(std::make_unique<KOReaderSyncActivity>(
        renderer, mappedInput, epub->getPath(), getCurrentPosition(), SavedProgressPosition{}, "",
        /*pluginEventsOnly=*/true));
    return true;
  }

  RenderLock renderLock;

  const int currentPage = section ? section->currentPage : nextPageNumber;
  const int totalPages = section ? section->estimatedTotalPages() : cachedChapterTotalPageCount;

  CrossPointPosition localPos = getCurrentPosition();
  SavedProgressPosition localKoPos;
  const int tocIdx = epub->getTocIndexForSpineIndex(currentSpineIndex);
  std::string localChapterName = (tocIdx >= 0) ? epub->getTocItem(tocIdx).title : "";
  const std::string savedEpubPath = epub->getPath();

  if (!saveProgress(currentSpineIndex, currentPage, totalPages)) {
    LOG_ERR("KOSync", "Aborting sync because current progress could not be saved");
    pendingSyncSaveError = true;
    requestUpdate();
    return true;
  }

  LOG_DBG("KOSync", "Releasing epub for sync (heap before: %u)", (unsigned)ESP.getFreeHeap());
  {
    if (section) {
      nextPageNumber = section->currentPage;
    }
    discardOverlayPage();
    ImageBlock::releaseRenderCache();
    ImageBlock::setExtractor(nullptr, nullptr);
    section.reset();
    if (auto* fcm = renderer.getFontCacheManager()) {
      fcm->releaseSdFontCaches();
    }
    // No rendering may run while the chapter mapper borrows the framebuffer.
    {
      GfxRenderer::FrameBufferLoan loan(renderer);
      localKoPos = ProgressMapper::toSavedProgress(epub, localPos);
    }
    // The destructor can no longer save the back-stack once epub is gone.
    if (footnoteDepth > 0) saveLinkStack();
    epub.reset();
  }
  LOG_DBG("KOSync", "Epub released (heap after: %u)", (unsigned)ESP.getFreeHeap());

  activityManager.replaceActivity(std::make_unique<KOReaderSyncActivity>(
      renderer, mappedInput, savedEpubPath, localPos, std::move(localKoPos), std::move(localChapterName)));
  return true;
}

void EpubReaderActivity::applyInitialOrientation() {
  ReaderActivity::applyInitialOrientation();
  appliedOrientation = SETTINGS.orientation;
}

void EpubReaderActivity::applyOrientation(const uint8_t orientation) {
  // Also runs when SETTINGS already holds the new value but this layout was
  // built for the old one — that is what an external change looks like here.
  if (SETTINGS.orientation == orientation && appliedOrientation == orientation) {
    return;
  }

  RenderLock lock(*this);
  if (section) {
    rememberCurrentContentOffset();
    cachedSpineIndex = currentSpineIndex;
    cachedChapterTotalPageCount = section->pageCount;
    nextPageNumber = section->currentPage;
  }

  if (SETTINGS.orientation != orientation) {
    SETTINGS.orientation = orientation;
    if (!saveBookReaderSettingsLocked()) LOG_ERR("ERS", "Book orientation was not saved");
  }
  ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
  appliedOrientation = orientation;
  section.reset();
}

void EpubReaderActivity::cycleAutoPageTurn() {
  const int next = ((automaticPageTurnActive ? autoTurnOption : 0) + 1) % static_cast<int>(std::size(PAGE_TURN_RATES));
  toggleAutoPageTurn(static_cast<uint8_t>(next));
  requestUpdate();
}

void EpubReaderActivity::toggleAutoPageTurn(const uint8_t selectedPageTurnOption) {
  if (selectedPageTurnOption == 0 || selectedPageTurnOption >= std::size(PAGE_TURN_RATES)) {
    autoTurnOption = 0;
    automaticPageTurnActive = false;
    return;
  }
  autoTurnOption = selectedPageTurnOption;
  startAutoPageTurn(60 / PAGE_TURN_RATES[selectedPageTurnOption]);
}

void EpubReaderActivity::openAutoTurnIntervalPicker() {
  const uint8_t saved = SETTINGS.bookAutoTurnSeconds();
  auto picker = makeUniqueNoThrow<IntervalSelectionActivity>(
      renderer, mappedInput, "AutoTurnInterval", StrId::STR_AUTO_TURN_INTERVAL,
      saved ? saved : autoturn::DefaultSeconds, autoturn::MinimumSeconds, autoturn::MaximumSeconds, 1, 5,
      StrId::STR_STATS_SECONDS_FORMAT, true);
  if (!picker) {
    LOG_ERR("ERS", "Could not allocate auto-turn interval picker");
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
    const auto* interval = std::get_if<IntervalResult>(&result.data);
    if (!result.isCancelled && interval && interval->value >= autoturn::MinimumSeconds &&
        interval->value <= autoturn::MaximumSeconds) {
      autoTurnOption = 0;
      startAutoPageTurn(static_cast<uint8_t>(interval->value));
    }
    requestUpdate();
  });
}

void EpubReaderActivity::startAutoPageTurn(uint8_t seconds) {
  pendingManualTurn = 0;
  pendingManualTurnTouch = false;
  if (SETTINGS.bookAutoTurnSeconds() != seconds) {
    RenderLock lock;
    SETTINGS.setBookAutoTurnSeconds(seconds);
    saveBookReaderSettingsLocked();
  }
  lastPageTurnTime = millis();
  pageTurnDuration = seconds * 1000UL;
  automaticPageTurnActive = true;

  const int statusBarHeight = UITheme::getReaderBottomBarHeight(renderer, automaticPageTurnActive);
  if (statusBarHeight == 0 || statusBarHeight == UITheme::getInstance().getProgressBarHeight()) {
    RenderLock lock;
    if (section) {
      rememberCurrentContentOffset();
      cachedSpineIndex = currentSpineIndex;
      cachedChapterTotalPageCount = section->pageCount;
      nextPageNumber = section->currentPage;
    }
    section.reset();
  }
}

bool EpubReaderActivity::pageTurn(bool isForwardTurn) {
  if (!section) return false;
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
  if (isForwardTurn) {
    RenderLock lock;
    if (!section) return false;
#if !defined(CROSSPOINT_EXPERIMENTAL_DEFERRED_AUTOMATION)
    if (SETTINGS.moveFinishedToReadFolder && !isInReadFolder(bookPath)) {
      if (completionPrompt.queued()) completionPrompt.shown();
    } else {
#endif
      if (completionPrompt.queued()) return false;
      const bool finishedChapter = !section->isBuilding() && !section->isPartial() && section->pageCount > 0 &&
                                   section->currentPage >= section->pageCount - 1;
      bool completed = false;
      const bool statusKnown = readingStats.completionStatus(completed);
      if (footnoteDepth == 0 && finishedChapter && statusKnown)
        completionPrompt.observe(currentSpineIndex, 1.0f, completed);
      if (footnoteDepth == 0 && statusKnown &&
          completionPrompt.queueOnChapterExit(currentSpineIndex, finishedChapter)) {
        pendingManualTurn = 0;
        pendingManualTurnTouch = false;
        lastPageTurnTime = millis();
        requestUpdate();
        return false;
      }
#if !defined(CROSSPOINT_EXPERIMENTAL_DEFERRED_AUTOMATION)
    }
#endif
  }
#endif
  // A "Bluetooth failed" note has been read: the page this turn paints shows the title again.
  bleturner::acknowledgeLinkNote();
  {
    RenderLock lock;
    clearDeferredReposition();
  }
  if (isForwardTurn) {
    // A partial index ends at its last cached page. renderBook extends it on demand.
    const bool indexedPageAhead = section->currentPage < section->pageCount - 1;
    if (indexedPageAhead || section->isBuilding() || section->isPartial()) {
      // A failed extension drops the section. Reopen at the last indexed page on retry.
      if (!indexedPageAhead && section->pageCount > 0) nextPageNumber = section->pageCount - 1;
      section->currentPage++;
      lastPageTurnTime = millis();
      return true;
    } else if (currentSpineIndex + 1 < epub->getSpineItemsCount()) {
      RenderLock lock;
      nextPageNumber = 0;
      currentSpineIndex++;
      section.reset();
      lastPageTurnTime = millis();
      return true;
    } else {
      currentSpineIndex = epub->getSpineItemsCount();
      lastPageTurnTime = millis();
      return true;
    }
  } else {
    if (section->currentPage > 0) {
      section->currentPage--;
      lastPageTurnTime = millis();
      return true;
    } else if (currentSpineIndex > 0) {
      RenderLock lock;
      nextPageNumber = 0;
      pendingPageJump = std::numeric_limits<uint16_t>::max();
      currentSpineIndex--;
      section.reset();
      lastPageTurnTime = millis();
      return true;
    }
  }
  return false;
}

bool EpubReaderActivity::skipPages(int amount) {
  if (!section) return false;
  bleturner::acknowledgeLinkNote();
  if (amount > 0) {
    RenderLock lock;
    nextPageNumber = 0;
    currentSpineIndex++;
    section.reset();
    return true;
  } else {
    if (section->currentPage > 0) {
      section->currentPage = 0;
      return true;
    } else if (currentSpineIndex > 0) {
      RenderLock lock;
      nextPageNumber = 0;
      currentSpineIndex--;
      section.reset();
      return true;
    }
  }
  return false;
}

// Failed protected open: show the standard option dialog (wrapped message)
// instead of silently falling back to the previous screen. Exact error
// strings are set by openProtectedBook (ContentProtection.cpp).
bool EpubReaderActivity::handleLoadFailure() {
  if (loadProtectionError.empty()) return false;
  const std::string& perr = loadProtectionError;
  StrId msg = StrId::STR_DRM_PROTECTED_FILE;
  bool offerSync = false;
  if (perr == "access expired") {
    msg = StrId::STR_LOAN_EXPIRED;
  } else if (perr == "loan date unverified") {
    msg = StrId::STR_LOAN_TIME_UNVERIFIED;
    offerSync = true;
  }
  const char* options[2] = {I18N.get(offerSync ? StrId::STR_CLOCK_SYNC_NOW : StrId::STR_OK_BUTTON),
                            I18N.get(StrId::STR_OK_BUTTON)};
  loadFailurePopup.showMessage("", I18N.get(msg), options, offerSync ? 2 : 1, 0, [this, offerSync](const int index) {
    if (offerSync && index == 0) {
      beginLoanTimeSync();
      return;
    }
    finish();
  });
  requestUpdate();
  return true;  // stay alive; the popup's Back dismiss lands in loop()'s !epub finish
}

void EpubReaderActivity::beginLoanTimeSync() {
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    LOG_ERR("ERS", "OOM: Wi-Fi selection for loan time sync");
    finish();
    return;
  }
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    if (result.isCancelled || WiFi.status() != WL_CONNECTED) {
      finish();
      return;
    }
    GUI.drawPopup(renderer, tr(STR_SYNCING_TIME));
    const bool synced = trustedtime::syncNow(5000);
    WiFi.disconnect(false);
    delay(30);
    if (!synced) {
      // Reopening would hit the same unverified-time refusal: offer a retry.
      const char* options[2] = {I18N.get(StrId::STR_RETRY), I18N.get(StrId::STR_OK_BUTTON)};
      loadFailurePopup.showMessage("", I18N.get(StrId::STR_CLOCK_SYNC_FAIL), options, 2, 0, [this](const int index) {
        if (index == 0) {
          beginLoanTimeSync();
          return;
        }
        finish();
      });
      requestUpdate();
      return;
    }
    APP_STATE.openEpubPath = bookPath;
    APP_STATE.saveToFile();
    // Reboot straight back into this book with a clean heap (no-op on touch
    // boards, which fall through to the in-place relaunch below).
    silentRestartToReader();
    activityManager.goToReader(bookPath);
  });
}

void EpubReaderActivity::render(RenderLock&& lock) {
  if (loadFailurePopup.isActive()) {
    renderer.clearScreen();
    loadFailurePopup.processRender(renderer, mappedInput);
    return;
  }
  if (pendingSavedView) return;
  ReaderActivity::render(std::move(lock));
}

bool EpubReaderActivity::showPendingFormatWarning() {
  if (pendingBookSettingsSaveError.exchange(false))
    GUI.drawPopup(renderer, tr(STR_BOOK_SETTINGS_SAVE_FAILED));
  else if (pendingFontPickerMemoryError.exchange(false))
    GUI.drawPopup(renderer, tr(STR_MEMORY_ERROR));
  else if (pendingFontCycleError.exchange(false))
    GUI.drawPopup(renderer, tr(STR_FONT_CYCLE_FAILED));
  else if (pendingFontListRefresh.exchange(false))
    GUI.drawPopup(renderer, tr(STR_FONT_CYCLE_REFRESH));
  else
    return false;
  return true;
}

bool EpubReaderActivity::formatPopupVisible() const {
  return pendingSyncSaveError || showBookmarkMessage || showDictionaryMessage || showFontDamagedMessage ||
         showRenderRecoveryMessage || showClippingMessage;
}

bool EpubReaderActivity::remoteShortcut(const bool readerMenu) {
  if (!section) return false;
  automaticPageTurnActive = false;
  if (!readerMenu) {
    startClipSelection();
  } else if (usesToolbarMenu()) {
    openOverlay(Overlay::Toolbar);
  } else {
    openReaderMenu();
  }
  return true;
}

bool EpubReaderActivity::isAtEndOfBook() const { return epub && currentSpineIndex >= epub->getSpineItemsCount(); }

void EpubReaderActivity::onReturnFromEndOfBook() {
  if (epub && epub->getSpineItemsCount() > 0) {
    currentSpineIndex = epub->getSpineItemsCount() - 1;
    nextPageNumber = 0;
    pendingPageJump = std::numeric_limits<uint16_t>::max();
  }
}

// A started build runs to the end of the chapter, one bounded step per idle loop frame, so the
// parser and its page LUT are freed soon (and a radio stopped for the build comes back with no
// parser alive). Not while the radio holds the heap, and not in a spine whose background build
// failed.
bool EpubReaderActivity::backgroundBuildWanted() const {
  return section && section->isBuilding() && !bleturner::holdsHeap() && currentSpineIndex != backgroundBuildFailedSpine;
}

bool EpubReaderActivity::skipLoopDelay() {
  // The main loop holds the render lock while querying this hint. It keeps yielding while a button
  // is down: a press that starts inside a long build step gets its second debounce sample ~5 ms
  // after the step instead of after a 10 ms sleep.
  return overlay == Overlay::None && !buildHeapPaused && backgroundBuildWanted();
}

void EpubReaderActivity::renderBook() {
  currentPageLinks.clear();
  if (!epub) return;
#if FREEINK_DEVICE_X4PRO
  const bool timingEnabled = epubtiming::recorder.isRecording();
  const unsigned long frameStart = timingEnabled ? millis() : 0;
  bool didIndex = false;
#endif
  // A radio start in flight takes ~50 KB while the stack comes up: the page waits for it rather than
  // take the heap beside it (X3: abort() in a page restore at free 22,676 B). About 20 ms, once a visit.
  bleturner::settleStart();
  // Runs under the render task's RenderLock; catches every requestUpdate()
  // exit from the overlay while its deferred chrome refresh is still pending.
  settleOverlayRefresh();

  const auto showPendingSyncSaveError = [this]() {
    if (!pendingSyncSaveError) return;
    pendingSyncSaveError = false;
    GUI.drawPopup(renderer, tr(STR_SAVE_PROGRESS_FAILED));
  };

  const auto showBuildError = [this](const char* message = nullptr) {
    renderer.clearScreen();
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    GUI.drawPopup(renderer, message ? message : tr(STR_INDEX_FAILED));
    automaticPageTurnActive = false;
  };

  if (currentSpineIndex < 0) currentSpineIndex = 0;
  if (currentSpineIndex > epub->getSpineItemsCount()) currentSpineIndex = epub->getSpineItemsCount();

  if (currentSpineIndex == epub->getSpineItemsCount()) {
    return;
  }

  const auto pageLayout = readerPageLayout();
  const int orientedMarginTop = pageLayout.top;
  const int orientedMarginRight = pageLayout.right;
  const int orientedMarginBottom = pageLayout.bottom;
  const int orientedMarginLeft = pageLayout.left;
  const uint16_t viewportWidth = pageLayout.width;
  const uint16_t viewportHeight = pageLayout.height;
  if (section && (buildViewportWidth != viewportWidth || buildViewportHeight != viewportHeight)) {
    rememberCurrentContentOffset();
    cachedSpineIndex = currentSpineIndex;
    cachedChapterTotalPageCount = section->pageCount;
    nextPageNumber = section->currentPage;
    section.reset();
  }
  buildViewportWidth = viewportWidth;
  buildViewportHeight = viewportHeight;

  const ReaderRenderSpec renderSpec = effectiveRenderSpec(viewportWidth, viewportHeight, currentSpineIndex);
  const bool fullSectionIndexing = SETTINGS.indexingMethod == CrossPointSettings::INDEXING_FULL_SECTION;

  if (!section) {
    const auto filepath = epub->getSpineItem(currentSpineIndex).href;
    LOG_DBG("ERS", "Loading file: %s, index: %d", filepath.c_str(), currentSpineIndex);
    section = std::unique_ptr<Section>(new Section(epub, currentSpineIndex, renderer));
    partialRebuildStartFailed = false;

    const bool cacheLoaded = section->loadSectionFile(renderSpec);
    if (cacheLoaded) {
      cachedChapterTotalPageCount = 0;
      cachedVisibleTextOffset.reset();
    }
    const bool cacheComplete = cacheLoaded && !section->isPartial() && !pendingReferenceJump;
    const bool explicitOffsetJump = pendingOffsetJump.has_value();
    const std::optional<uint32_t> offsetJump = explicitOffsetJump ? pendingOffsetJump
                                               : (pendingReferenceJump || pendingPageJump.has_value() ||
                                                  !pendingAnchor.empty() || currentSpineIndex != cachedSpineIndex)
                                                   ? std::nullopt
                                                   : cachedVisibleTextOffset;
    if (!cacheComplete) {
      if (section->isPartial()) {
        LOG_DBG("ERS", "Partial cache found (%d pages), resuming build...", section->pageCount);
      } else {
        LOG_DBG("ERS", "Cache not found, building...");
      }

      const bool needsFullBuild = fullSectionIndexing || pendingPercentJump || pendingReferenceJump;
      if (needsFullBuild) {
        GUI.drawPopup(renderer, tr(STR_INDEXING));
        pagesUntilFullRefresh = 1;
        const auto popupFn = [this]() {
          if (renderer.hasFrameBuffer()) GUI.drawPopup(renderer, tr(STR_INDEXING));
        };
        if (!makeRoomForChapterBuild()) {
          section.reset();
          showBuildError(tr(STR_BT_BUILD_REFUSED));
          return;
        }
        GfxRenderer::FrameBufferLoan loan(renderer);
#if FREEINK_DEVICE_X4PRO
        didIndex = true;
#endif
        if (!section->createSectionFile(renderSpec, popupFn, pendingReferenceJump)) {
          LOG_ERR("ERS", "Failed to persist page data to SD");
          loan.end();
          if (tryRenderRecovery()) return;
          section.reset();
          showBuildError();
          return;
        }
        loan.end();
      } else {
        const int target = pendingPageJump.has_value() ? *pendingPageJump : (nextPageNumber < 0 ? 0 : nextPageNumber);
        const bool anchorJump = !pendingAnchor.empty();

        if (section->isPartial() &&
            (anchorJump ? section->getPageForAnchor(pendingAnchor).has_value()
                        : target + PARTIAL_REBUILD_START_MARGIN < static_cast<int>(section->pageCount))) {
          LOG_DBG("ERS", "Partial covers target %d of %d; deferring extension build", target, section->pageCount);
        } else {
          const size_t spineBytes =
              epub->getCumulativeSpineItemSize(currentSpineIndex) -
              (currentSpineIndex > 0 ? epub->getCumulativeSpineItemSize(currentSpineIndex - 1) : 0);
          const bool willInflate = !section->hasHtmlCache();
          bool showPopup;
          if (anchorJump) {
            showPopup = !section->findAnchor(pendingAnchor).has_value() && spineBytes > BUILD_POPUP_BYTE_THRESHOLD;
          } else {
            const bool targetAvailable = target < static_cast<int>(section->pageCount);
            showPopup = !targetAvailable && ((spineBytes > BUILD_POPUP_BYTE_THRESHOLD && willInflate) ||
                                             target > BUILD_POPUP_PAGE_THRESHOLD);
          }
          if (showPopup) {
            GUI.drawPopup(renderer, tr(STR_INDEXING));
            pagesUntilFullRefresh = 1;
          }
          buildPopupPending = !showPopup;
          // Section (re)builds are the heap-hungriest path (per-word
          // allocations for the whole section). Under TTF heap pressure, shed
          // every rebuildable font cache first — dropped glyphs re-fault on
          // demand after the build. Skipped for cpfont/builtin reading: the
          // release drops the persistent advance table and mini tables, which
          // would force SD metric re-reads on every fresh chapter for no gain.
          if (!renderer.getTtfFonts().empty()) {
            if (auto* fcm = renderer.getFontCacheManager()) {
              fcm->releaseSdFontCaches();
            }
          }
          if (!makeRoomForChapterBuild()) {
            section.reset();
            buildPopupPending = false;
            showBuildError(tr(STR_BT_BUILD_REFUSED));
            return;
          }
          LOG_DBG("ERS", "Heap before section build: %u (max block %u)", (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap());
          const unsigned long buildStartMs = millis();
          bool started;
          {
            GfxRenderer::FrameBufferLoan loan(renderer);
#if FREEINK_DEVICE_X4PRO
            didIndex = true;
#endif
            started = section->startBuild(renderSpec, [this] { showBuildPopup(renderer, pagesUntilFullRefresh); });
          }
          if (!started) {
            LOG_ERR("ERS", "Failed to start section build");
            if (tryRenderRecovery()) return;
            section.reset();
            buildPopupPending = false;
            showBuildError();
            return;
          }
          while (!section->isBuildComplete() &&
                 (anchorJump               ? !section->findAnchor(pendingAnchor)
                  : offsetJump.has_value() ? !section->buildReachedVisibleTextOffset(*offsetJump)
                                           : static_cast<int>(section->pageCount) <= target)) {
            if (buildPopupPending && millis() - buildStartMs >= BUILD_POPUP_DEADLINE_MS) {
              showBuildPopup(renderer, pagesUntilFullRefresh);
            }
            if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
              LOG_ERR("ERS", "Failed during incremental section build");
              if (tryRenderRecovery()) return;
              section.reset();
              buildPopupPending = false;
              showBuildError();
              return;
            }
          }
          buildPopupPending = false;
        }
      }
    } else {
      LOG_DBG("ERS", "Cache found, skipping build...");
    }

    if (pendingPageJump.has_value()) {
      section->currentPage = *pendingPageJump;
      pendingPageJump.reset();
    } else {
      section->currentPage = nextPageNumber;
      if (section->currentPage < 0) section->currentPage = 0;
    }

    if (offsetJump.has_value()) {
      if (const auto offsetPage = section->getPageForVisibleTextOffset(*offsetJump)) {
        section->currentPage = *offsetPage;
        clearDeferredReposition();
      }
    }
    if (explicitOffsetJump) {
      clearDeferredReposition();
    }
    pendingOffsetJump.reset();

    if (!pendingAnchor.empty()) {
      const auto page = section->findAnchor(pendingAnchor);
      if (page) {
        section->currentPage = *page;
        LOG_DBG("ERS", "Resolved anchor '%s' to page %d", pendingAnchor.c_str(), *page);
      }
      pendingAnchor.clear();
    }

    if (pendingReferenceJump) {
      const auto page = section->getReferenceTargetPage();
      if (!page) {
        section.reset();
        showBuildError();
        return;
      }
      section->currentPage = nextPageNumber = *page;
      pendingReferenceJump.reset();
    }
    if (pendingPercentJump && section->pageCount > 0) {
      int newPage = static_cast<int>(pendingSpineProgress * static_cast<float>(section->pageCount));
      if (pendingParagraphJump) {
        if (const auto paragraphPage = section->getPageForParagraphIndex(*pendingParagraphJump))
          newPage = *paragraphPage;
        pendingParagraphJump.reset();
      }

      if (newPage >= section->pageCount) newPage = section->pageCount - 1;
      section->currentPage = newPage;
      nextPageNumber = newPage;
      pendingPercentJump = false;
    }
  }

  // Full-section mode finishes the chapter here; incremental mode stops at the requested page.
  if ((section->isPartial() || section->isBuilding()) &&
      (fullSectionIndexing || section->currentPage >= static_cast<int>(section->pageCount)) &&
      !makeRoomForChapterBuild()) {
    section.reset();
    showBuildError(tr(STR_BT_BUILD_REFUSED));
    return;
  }
  if (section->isPartial() && (fullSectionIndexing || section->currentPage >= static_cast<int>(section->pageCount))) {
    GUI.drawPopup(renderer, tr(STR_INDEXING));
    pagesUntilFullRefresh = 1;
  }
  while (section->isPartial() &&
         (fullSectionIndexing || section->currentPage >= static_cast<int>(section->pageCount))) {
#if FREEINK_DEVICE_X4PRO
    didIndex = true;
#endif
    if (!section->isBuilding() && !section->startBuild(renderSpec)) {
      LOG_ERR("ERS", "Failed to start partial extension build");
      if (tryRenderRecovery()) return;
      section.reset();
      showBuildError();
      return;
    }
    while (!section->isBuildComplete() &&
           (fullSectionIndexing || section->currentPage >= static_cast<int>(section->pageCount))) {
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
        LOG_ERR("ERS", "Failed during incremental section build");
        if (tryRenderRecovery()) return;
        section.reset();
        showBuildError();
        return;
      }
    }
  }
  if (section->isBuilding()) {
    while (!section->isBuildComplete() &&
           (fullSectionIndexing || section->currentPage >= static_cast<int>(section->pageCount))) {
#if FREEINK_DEVICE_X4PRO
      didIndex = true;
#endif
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
        LOG_ERR("ERS", "Failed during incremental section build");
        if (tryRenderRecovery()) return;
        section.reset();
        showBuildError();
        return;
      }
    }
  }

  if (!section->isBuilding() && section->pageCount > 0 &&
      section->currentPage >= static_cast<int>(section->pageCount)) {
    section->currentPage = section->pageCount - 1;
  }

  applyDeferredReposition();

  renderer.clearScreen();

  if (section->pageCount == 0) {
    LOG_DBG("ERS", "No pages to render");
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_EMPTY_CHAPTER), true, EpdFontFamily::BOLD);
    renderStatusBar();
    renderer.displayBuffer();
    pageBufferStale = false;
    automaticPageTurnActive = false;
    showPendingSyncSaveError();
    return;
  }

  if (section->currentPage < 0 || section->currentPage >= section->pageCount) {
    LOG_DBG("ERS", "Page out of bounds: %d (max %d)", section->currentPage, section->pageCount);
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_OUT_OF_BOUNDS), true, EpdFontFamily::BOLD);
    renderStatusBar();
    renderer.displayBuffer();
    automaticPageTurnActive = false;
    showPendingSyncSaveError();
    return;
  }

  updateBookmarkFlag();

  {
    auto p = section->loadPage(section->currentPage);
    if (!p) {
      LOG_ERR("ERS", "Failed to load page from SD - clearing section cache");
      automaticPageTurnActive = false;
      const bool giveUp = ++pageLoadRetryCount > MAX_PAGE_LOAD_RETRIES;
      nextPageNumber = section->currentPage;
      section->abandonBuild();
      section->clearCache();
      section.reset();
      if (giveUp) {
        LOG_ERR("ERS", "Page load retry limit reached, aborting");
        pageLoadRetryCount = 0;
        renderer.clearScreen();
        renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
        renderer.displayBuffer();
        showPendingSyncSaveError();
        return;
      }
      requestUpdate();
      showPendingSyncSaveError();
      return;
    }
    pageLoadRetryCount = 0;

    currentPageVisibleOffset = p->visibleTextOffset;
    visibleOffsetSpine = currentSpineIndex;
    currentPageFootnotes = std::move(p->footnotes);
    currentPageLinks = std::move(p->links);
    currentPageLinkMarginLeft = orientedMarginLeft;
    currentPageLinkMarginTop = orientedMarginTop;

    // The overlay and non-tiled grayscale renderer share the renderer's single
    // stored-BW slot. Release the old page snapshot before renderContents()
    // needs that slot, then snapshot the newly rendered page below.
    discardOverlayPage();

#if FREEINK_DEVICE_X4PRO
    const bool illustrated = timingEnabled && !didIndex && p->hasImages();
#endif
    const auto start = millis();
    renderContents(std::move(p), orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft);
#if defined(CROSSPOINT_EXPERIMENTAL_PAGE_OVERLAY)
    renderedSleepLayout = sleepPageLayoutSignature();
#endif
    LOG_DBG("ERS", "Rendered page in %dms", millis() - start);
    lastRenderCompleteMs = millis();
#if FREEINK_DEVICE_X4PRO
    if (timingEnabled) {
      using epubtiming::PageKind;
      const auto kind = didIndex ? PageKind::Indexing : illustrated ? PageKind::Illustrated : PageKind::Text;
      epubtiming::recorder.record(kind, static_cast<uint32_t>(lastRenderCompleteMs - frameStart));
    }
#endif
    markPageRendered();
    if (renderRecovery.pageRendered(currentSpineIndex)) {
      showRenderRecoveryMessage = true;
      renderRecoveryMessageTime = millis();
    }
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
    observeCompletionPosition();
#endif
  }

  const int totalPages = section->estimatedTotalPages();
  if (currentSpineIndex != lastSavedSpineIndex || section->currentPage != lastSavedPage ||
      totalPages != lastSavedPageCount || currentPageVisibleOffset != lastSavedVisibleOffset) {
#if FREEINK_DEVICE_X4PRO
    const uint32_t saveStart = timingEnabled ? millis() : 0;
#endif
    const bool saved = saveProgress(currentSpineIndex, section->currentPage, totalPages);
#if FREEINK_DEVICE_X4PRO
    if (timingEnabled) epubtiming::recorder.recordProgressSave({static_cast<uint32_t>(millis()) - saveStart, saved});
#endif
    if (saved) {
      lastSavedSpineIndex = currentSpineIndex;
      lastSavedPage = section->currentPage;
      lastSavedPageCount = totalPages;
      lastSavedVisibleOffset = currentPageVisibleOffset;
    }
  }

  showPendingSyncSaveError();

  if (pendingScreenshot) {
    pendingScreenshot = false;
    ScreenshotUtil::takeScreenshot(renderer);
  }

  if (showBookmarkMessage) {
    GUI.drawPopup(renderer, I18N.get(bookmarkMessage));
  }

  if (showDictionaryMessage) {
    GUI.drawPopup(renderer, tr(STR_DICT_NO_DICT_SET));
  }

  // Glyphs of a damaged .cpfont draw as blanks; say why, once per loaded font.
  if (SdCardFont::takeCorruptGlyphNotice()) {
    showFontDamagedMessage = true;
    fontDamagedMessageTime = millis();
  }
  if (showFontDamagedMessage) {
    GUI.drawPopup(renderer, tr(STR_FONT_DAMAGED));
  }
  if (showRenderRecoveryMessage)
    GUI.drawPopup(renderer, I18N.get(renderRecovery.safeActive() ? StrId::STR_RENDER_RECOVERED_SAFE
                                                                 : StrId::STR_RENDER_RECOVERED));

  if (showClippingMessage) {
    GUI.drawPopup(renderer, I18N.get(clippingMessage));
  }

  pageBufferStale = false;  // the page is back in the framebuffer

  // Toolbar menu: overlay the toolbar / panel on top of the freshly rendered page.
  if (overlay != Overlay::None && usesToolbarMenu()) {
    // The page just re-rendered under the overlay: refresh the snapshot that
    // backs panel->toolbar restores (any previous copy is stale).
    overlayPageStored = renderer.storeBwBuffer();
    renderOverlay();
    // An open option picker rides on top of the freshly drawn panel.
    if (overlayPopup.isActive()) overlayPopup.render(renderer);
    // FAST, same as openOverlay: HALF's inverting pass flashes the sheet
    // (white, in night mode) on every repaint under an open panel. Any AA
    // residue a FAST differential leaves under the chrome has not shown in
    // practice; restore a HALF cleanup here if text ever visibly ghosts
    // through the sheet (see #2190 for the mechanism).
    pushOverlayRefresh();
  }
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_PREFETCH)
  prefetchNextChapter(viewportWidth, viewportHeight);
#endif
}

#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_PREFETCH)
bool EpubReaderActivity::hasChapterPrefetchRoom(const bool starting) const {
  const auto heap = HalMemory::getDefaultHeap();
  const auto internal = HalMemory::getInternalHeap();
  // Admission leaves room for the inflater's ~43 KiB scratch without borrowing the display buffer.
  return heap.freeBytes >= (starting ? 96U : 32U) * 1024 && heap.largestBlockBytes >= (starting ? 48U : 16U) * 1024 &&
         internal.freeBytes >= (starting ? 32U : 16U) * 1024 &&
         internal.largestBlockBytes >= (starting ? 16U : 8U) * 1024;
}

void EpubReaderActivity::armChapterPrefetch() {
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock() || !epub || !section || section->isBuilding() || section->isPartial() ||
      section->pageCount == 0 || section->currentPage + 2 < section->pageCount || overlay != Overlay::None ||
      hasPendingReaderInput() || bleturner::holdsHeap() || currentSpineIndex + 1 >= epub->getSpineItemsCount() ||
      prefetchAttemptedSpine == currentSpineIndex || !lastRenderCompleteMs || millis() - lastRenderCompleteMs < 400)
    return;
  bool ready = hasChapterPrefetchRoom(true);
  if (reclaimBackgroundCachesIfNeeded(ready)) ready = hasChapterPrefetchRoom(true);
  if (!ready) return;
  const uint32_t sequence = prefetchInputSequence.load(std::memory_order_relaxed);
  if (prefetchArmedSpine == currentSpineIndex && prefetchArmedSequence == sequence) return;
  prefetchArmedSpine = currentSpineIndex;
  prefetchArmedSequence = sequence;
  activityManager.requestBackgroundRender();
}

void EpubReaderActivity::prefetchNextChapter(const uint16_t viewportWidth, const uint16_t viewportHeight) {
  const uint32_t sequence = prefetchArmedSequence;
  const bool armed = prefetchArmedSpine == currentSpineIndex;
  prefetchArmedSpine = -1;
  if (!epub || !section || section->isBuilding() || section->isPartial() || section->pageCount == 0 ||
      section->currentPage + 2 < section->pageCount || overlay != Overlay::None || bleturner::holdsHeap() || !armed ||
      prefetchInputSequence.load(std::memory_order_relaxed) != sequence ||
      prefetchAttemptedSpine == currentSpineIndex || currentSpineIndex + 1 >= epub->getSpineItemsCount() ||
      !hasChapterPrefetchRoom(true))
    return;
  prefetchAttemptedSpine = currentSpineIndex;
  auto next = makeUniqueNoThrow<Section>(epub, currentSpineIndex + 1, renderer);
  if (!next) return;
  const ReaderRenderSpec spec = effectiveRenderSpec(viewportWidth, viewportHeight, currentSpineIndex + 1);
  if (next->loadSectionFile(spec) && !next->isPartial()) return;
  if (prefetchInputSequence.load(std::memory_order_relaxed) != sequence) return;
  prefetchStartedMs = millis();
  const auto cancelled = [](void* context) {
    const auto* reader = static_cast<EpubReaderActivity*>(context);
    return reader->prefetchInputSequence.load(std::memory_order_relaxed) != reader->prefetchArmedSequence ||
           static_cast<uint32_t>(millis() - reader->prefetchStartedMs) >= PREFETCH_WORK_LIMIT_MS ||
           bleturner::holdsHeap() || !reader->hasChapterPrefetchRoom(false);
  };
  const uint32_t loansBefore = renderer.frameBufferLoanCount();
  if (next->startBuild(spec, nullptr, cancelled, this)) {
    while (!cancelled(this) && next->isBuilding()) {
      if (!next->buildSomeMore(1, nullptr, cancelled, this)) break;
      if (next->isBuilding()) delay(1);
    }
  }
  // The destructor suspends any incomplete build before the next reader action.
  next.reset();
  if (renderer.frameBufferLoanCount() != loansBefore) {
    pageBufferStale = true;
    requestUpdate();
  }
}
#endif

void EpubReaderActivity::onEndOfBookRendered() {
  automaticPageTurnActive = false;
  if (pendingSyncSaveError) {
    pendingSyncSaveError = false;
    GUI.drawPopup(renderer, tr(STR_SAVE_PROGRESS_FAILED));
  }
}

bool EpubReaderActivity::applyDeferredReposition() {
  if ((!cachedVisibleTextOffset.has_value() && cachedChapterTotalPageCount == 0) || !section || section->isBuilding()) {
    return false;
  }
  bool changed = false;
  if (currentSpineIndex == cachedSpineIndex) {
    int newPage = section->currentPage;
    bool mappedOffset = false;
    if (cachedVisibleTextOffset.has_value()) {
      if (const auto offsetPage = section->getPageForVisibleTextOffset(*cachedVisibleTextOffset)) {
        newPage = *offsetPage;
        mappedOffset = true;
      }
    }
    if (!mappedOffset && cachedChapterTotalPageCount > 0 && section->pageCount != cachedChapterTotalPageCount) {
      const float progress = static_cast<float>(section->currentPage) / static_cast<float>(cachedChapterTotalPageCount);
      newPage = static_cast<int>(progress * static_cast<float>(section->pageCount));
    }
    if (newPage < 0) newPage = 0;
    if (section->pageCount > 0 && newPage >= static_cast<int>(section->pageCount)) {
      newPage = section->pageCount - 1;
    }
    if (newPage != section->currentPage) {
      section->currentPage = newPage;
      changed = true;
    }
  }
  clearDeferredReposition();
  return changed;
}

void EpubReaderActivity::clearDeferredReposition() {
  cachedChapterTotalPageCount = 0;
  cachedVisibleTextOffset.reset();
  pendingOffsetJump.reset();
  pendingParagraphJump.reset();
  pendingPercentJump = false;
  pendingReferenceJump.reset();
}

bool EpubReaderActivity::saveProgress(int spineIndex, int currentPage, int pageCount) {
  std::optional<uint32_t> offset;
  if (section && spineIndex == currentSpineIndex && currentPage >= 0 && currentPage < section->pageCount) {
    offset = (currentPage == section->currentPage && currentPageVisibleOffset.has_value())
                 ? currentPageVisibleOffset
                 : section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage));
  }
  return EpubReaderUtils::saveProgress(*epub, spineIndex, currentPage, pageCount, offset);
}

void EpubReaderActivity::rememberCurrentContentOffset() {
  cachedVisibleTextOffset.reset();
  if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
    cachedVisibleTextOffset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(section->currentPage));
  }
}

void EpubReaderActivity::renderContents(std::unique_ptr<Page> page, const int orientedMarginTop,
                                        const int orientedMarginRight, const int orientedMarginBottom,
                                        const int orientedMarginLeft) {
  const ReaderUtils::ReaderRefreshScope readerRefresh;
  const auto t0 = millis();
  const int fontId = SETTINGS.getReaderFontId();
  ImageBlock::clearRenderFailures();

  struct PxcSlotGuard {
    ~PxcSlotGuard() { ImageBlock::releaseRenderCache(); }
  } pxcSlotGuard;

  const auto drawMarkers = [&] {
    if (SETTINGS.publisherPageNumbers && page->publisherPageMarkerCount)
      drawPublisherPageMarkers(renderer, *page, orientedMarginTop, renderer.getScreenHeight() - orientedMarginBottom,
                               orientedMarginLeft);
  };
  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
  drawMarkers();
  // Scan the status bar too: a CJK book/chapter title redirected to the SD
  // fallback font joins the page's single batch prewarm instead of triggering
  // its own SD pass after the scope ends.
  renderStatusBar();
  scope.endScanAndPrewarm();
  const auto tPrewarm = millis();

  // Black & White images: the page turns as plain B/W, images dither in the
  // B/W pass and text keeps its usual anti-aliasing.
  const bool imageGrayscale = SETTINGS.imageRendering != CrossPointSettings::IMAGES_DISPLAY_BW;
  struct DitherScope {
    GfxRenderer& renderer;
    ~DitherScope() { renderer.setDitherImagesInBw(false); }
  } ditherScope{renderer};
  renderer.setDitherImagesInBw(!imageGrayscale);
  const bool pageHasImages = imageGrayscale && page->hasImages();
  const bool pageHasImagesNeedingDecode = pageHasImages && page->hasImagesNeedingDecode();
  const bool manualRefreshPending = forcedRefreshPending;
  forcedRefreshPending = false;
  const bool cleanImageBasePending = manualRefreshPending || pagesUntilFullRefresh <= 1;
  const bool needsTextGrayscale = SETTINGS.textAntiAliasing;
  const bool needsAnyGrayscale = needsTextGrayscale || (pageHasImages && !BoardConfig::isEegoA4());
  const bool absoluteImageGrayscale = pageHasImages && !gpio.deviceIsX3() &&
                                      display.getController() == HalDisplay::Controller::UC8279 &&
                                      renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const auto grayscale = renderer.grayscaleCapabilities(absoluteImageGrayscale ? HalDisplay::GrayscaleMode::Absolute
                                                                               : HalDisplay::GrayscaleMode::Overlay);
  const bool tiledGrayscale = needsAnyGrayscale && grayscale.stripUploads;
  // A combined text refresh stages the base and gray planes before one panel activation.
  const bool combinedGrayscaleBase =
      tiledGrayscale && !pageHasImages && grayscale.base == HalDisplay::GrayscaleBase::Combined;
  const bool overlapRefresh = tiledGrayscale && grayscale.asyncBase && !pageHasImages;
  auto renderGrayscalePass = [&]() {
    // Full-page planes must also carry highlights and reader chrome.
    const bool redrawWholePage = absoluteImageGrayscale || BoardConfig::isEegoA4();
    if (redrawWholePage) drawClippingHighlights(*page, fontId, orientedMarginTop, orientedMarginLeft);
    if (absoluteImageGrayscale || needsTextGrayscale) {
      const GfxRenderer::ReaderTextScope textInk(renderer, needsTextGrayscale, SETTINGS.textDarkness);
      page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    } else {
      page->renderImages(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    }
    if (redrawWholePage || needsTextGrayscale) drawMarkers();
    if (redrawWholePage) renderStatusBar();
  };

  const auto drawBasePage = [&](bool placeholders) {
    page->renderWithRuling(renderer, fontId, orientedMarginLeft, orientedMarginTop,
                           renderer.getScreenWidth() - orientedMarginRight,
                           renderer.getScreenHeight() - orientedMarginBottom, SETTINGS.getReaderLineCompression(),
                           SETTINGS.ruledLines, placeholders);
  };
  if (pageHasImagesNeedingDecode) {
    drawBasePage(true);
    drawMarkers();
    renderStatusBar();
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    renderer.clearScreen();
  }

  drawClippingHighlights(*page, fontId, orientedMarginTop, orientedMarginLeft);
  drawBasePage(false);
  drawMarkers();
  renderStatusBar();
  const auto tBwRender = millis();

  if (absoluteImageGrayscale) {
    const auto baseMode = cleanImageBasePending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
    if (!renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, baseMode)) {
      LOG_ERR("ERS", "Could not start absolute image page; displaying B/W");
      ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
      return;
    }
    LOG_DBG("ERS", "UC8279 image page: absolute quality waveform");
    pagesUntilFullRefresh = 1;
  } else if (pageHasImages) {
    // Image pages use one base refresh before the grayscale pass. FAST leaves
    // the panel receptive to the gray waveform; pending cleanup still honors
    // the scheduled/manual HALF refresh.
    renderer.displayBuffer(cleanImageBasePending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    pagesUntilFullRefresh = 1;
  } else if (combinedGrayscaleBase) {
    // Stash the base without activating; displayGrayBuffer() below commits
    // base + grays as one waveform.
    ReaderUtils::displayBaseWithRefreshCycle(renderer, pagesUntilFullRefresh);
  } else if (needsAnyGrayscale) {
    if (pagesUntilFullRefresh <= 1) {
      // A cleanup refresh settles X3 correctly only when its grayscale
      // preconditioning waveform runs before the gray planes are written.
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      renderer.preconditionGrayscale();
      pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
    } else if (overlapRefresh) {
      ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh, /*async=*/true);
    } else {
      renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
      pagesUntilFullRefresh--;
    }
  } else {
    ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
  }
  const auto tDisplay = millis();

  if (tiledGrayscale) {
    constexpr int STRIP_ROWS = 80;
    const int gh = renderer.getDisplayHeight();
    const int gwBytes = renderer.getDisplayWidthBytes();
    const size_t planeBytes = static_cast<size_t>(gwBytes) * gh;

    auto renderPlaneToBuffer = [&](const bool lsbPlane, uint8_t* buf) {
      renderer.setRenderMode(lsbPlane ? GfxRenderer::GRAYSCALE_LSB : GfxRenderer::GRAYSCALE_MSB);
      renderer.beginStripTarget(buf, 0, gh);
      renderer.prepareGrayscalePlane(absoluteImageGrayscale && SETTINGS.ruledLines);
      renderGrayscalePass();
      renderer.endStripTarget();
    };

    HalMemory::PsramBuffer lsbPsram, msbPsram;
#if FREEINK_DEVICE_X4PRO
    // SSD1677 accepts aligned PSRAM directly. The one-pass UC drivers copy
    // each submitted plane, so a single buffer can serve both planes.
    constexpr size_t X4_PRO_PLANE_BYTES = 800 * 480 / 8;
    const bool canUsePsramPlane = display.getController() == HalDisplay::Controller::SSD1677 ||
                                  grayscale.base == HalDisplay::GrayscaleBase::Combined;
    if (canUsePsramPlane && planeBytes == X4_PRO_PLANE_BYTES) {
      lsbPsram = HalMemory::allocatePsram(planeBytes);
      if (lsbPsram && overlapRefresh) msbPsram = HalMemory::allocatePsram(planeBytes);
    }
#endif
    constexpr size_t PLANE_BUF_HEADROOM = 60000;
    constexpr size_t PLANE_BUF_MAX_ALLOC_RESERVE = 16 * 1024;
    const auto planeBufFits = [planeBytes] {
      return ESP.getFreeHeap() >= planeBytes + PLANE_BUF_HEADROOM &&
             ESP.getMaxAllocHeap() >= planeBytes + PLANE_BUF_MAX_ALLOC_RESERVE;
    };
    auto lsbHeap = (!lsbPsram && overlapRefresh && planeBufFits()) ? makeUniqueNoThrow<uint8_t[]>(planeBytes) : nullptr;
    auto msbHeap = (lsbHeap && planeBufFits()) ? makeUniqueNoThrow<uint8_t[]>(planeBytes) : nullptr;
    auto* lsbPlaneBuf = lsbPsram ? lsbPsram.get() : lsbHeap.get();
    auto* msbPlaneBuf = msbPsram ? msbPsram.get() : msbHeap.get();

    if (lsbPlaneBuf) {
      renderPlaneToBuffer(true, lsbPlaneBuf);
      if (msbPlaneBuf) renderPlaneToBuffer(false, msbPlaneBuf);
      const auto tGrayRender = millis();

      renderer.waitRefreshComplete();
      const auto tWait = millis();

      renderer.writeGrayscalePlaneStrip(true, lsbPlaneBuf, 0, gh);
      unsigned long secondRenderMs = 0;
      if (!msbPlaneBuf) {
        const auto tSecondRender = millis();
        renderPlaneToBuffer(false, lsbPlaneBuf);
        secondRenderMs = millis() - tSecondRender;
      }
      renderer.writeGrayscalePlaneStrip(false, msbPlaneBuf ? msbPlaneBuf : lsbPlaneBuf, 0, gh);
      const auto tGrayWrite = millis();

      renderer.displayGrayBuffer();
      renderer.setRenderMode(GfxRenderer::BW);
      const auto tGrayDisplay = millis();

      renderer.cleanupGrayscaleWithFrameBuffer();
      const auto tEnd = millis();

      LOG_DBG("ERS",
              "Page render (buffered): prewarm=%lums bw_render=%lums display=%lums gray_render=%lums "
              "wait=%lums gray_write=%lums gray_display=%lums cleanup=%lums total=%lums (planes buffered: %d)",
              tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tGrayRender - tDisplay + secondRenderMs,
              tWait - tGrayRender, tGrayWrite - tWait - secondRenderMs, tGrayDisplay - tGrayWrite, tEnd - tGrayDisplay,
              tEnd - t0, msbPlaneBuf ? 2 : 1);
    } else {
      auto scratch = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(gwBytes) * STRIP_ROWS);
      renderer.waitRefreshComplete();
      if (!scratch) {
        LOG_ERR("ERS", "OOM: grayscale strip scratch (%d bytes); skipping AA this page", gwBytes * STRIP_ROWS);
        if (overlapRefresh || combinedGrayscaleBase) {
          // The BW refresh ran the shadow-free async path, so controller RAM's
          // differential baseline was never rebuilt. Even with AA skipped it must
          // be re-synced from the intact BW framebuffer, or the next differential
          // update diffs against stale contents. On the combined-base path the
          // base activation is still deferred; this cleanup commits it so the
          // page reaches the panel even without its grays.
          renderer.cleanupGrayscaleWithFrameBuffer();
        }
        if (absoluteImageGrayscale) {
          // Cancel the deferred image pass and present the intact monochrome page.
          renderer.setRenderMode(GfxRenderer::BW);
          ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
        }
      } else {
        renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
        for (int y = 0; y < gh; y += STRIP_ROWS) {
          const int rows = (gh - y < STRIP_ROWS) ? (gh - y) : STRIP_ROWS;
          renderer.beginStripTarget(scratch.get(), y, rows);
          renderer.prepareGrayscalePlane(absoluteImageGrayscale && SETTINGS.ruledLines);
          renderGrayscalePass();
          renderer.endStripTarget();
          renderer.writeGrayscalePlaneStrip(true, scratch.get(), y, rows);
        }
        const auto tGrayLsb = millis();

        renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
        for (int y = 0; y < gh; y += STRIP_ROWS) {
          const int rows = (gh - y < STRIP_ROWS) ? (gh - y) : STRIP_ROWS;
          renderer.beginStripTarget(scratch.get(), y, rows);
          renderer.prepareGrayscalePlane(absoluteImageGrayscale && SETTINGS.ruledLines);
          renderGrayscalePass();
          renderer.endStripTarget();
          renderer.writeGrayscalePlaneStrip(false, scratch.get(), y, rows);
        }
        const auto tGrayMsb = millis();

        renderer.displayGrayBuffer();
        renderer.setRenderMode(GfxRenderer::BW);
        const auto tGrayDisplay = millis();

        renderer.cleanupGrayscaleWithFrameBuffer();
        const auto tCleanup = millis();

        const auto tEnd = millis();
        LOG_DBG("ERS",
                "Page render (tiled): prewarm=%lums bw_render=%lums display=%lums gray_lsb=%lums "
                "gray_msb=%lums gray_display=%lums cleanup=%lums total=%lums",
                tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tGrayLsb - tDisplay, tGrayMsb - tGrayLsb,
                tGrayDisplay - tGrayMsb, tCleanup - tGrayDisplay, tEnd - t0);
      }
    }
  } else {
    if (needsAnyGrayscale) {
      if (!renderer.storeBwBuffer()) {
        LOG_ERR("ERS", "Failed to store BW buffer for grayscale render; skipping grayscale this page");
        if (absoluteImageGrayscale) {
          renderer.setRenderMode(GfxRenderer::BW);
          ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
        }
        return;
      }
      const auto tBwStore = millis();

      renderer.prepareGrayscalePlane(absoluteImageGrayscale && SETTINGS.ruledLines);
      renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
      renderGrayscalePass();
      renderer.copyGrayscaleLsbBuffers();
      const auto tGrayLsb = millis();

      renderer.prepareGrayscalePlane(absoluteImageGrayscale && SETTINGS.ruledLines);
      renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
      renderGrayscalePass();
      renderer.copyGrayscaleMsbBuffers();
      const auto tGrayMsb = millis();

      renderer.displayGrayBuffer();
      const auto tGrayDisplay = millis();
      renderer.setRenderMode(GfxRenderer::BW);
      renderer.restoreBwBuffer();
      const auto tBwRestore = millis();

      const auto tEnd = millis();
      LOG_DBG("ERS",
              "Page render: prewarm=%lums bw_render=%lums display=%lums bw_store=%lums "
              "gray_lsb=%lums gray_msb=%lums gray_display=%lums bw_restore=%lums total=%lums",
              tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tBwStore - tDisplay, tGrayLsb - tBwStore,
              tGrayMsb - tGrayLsb, tGrayDisplay - tGrayMsb, tBwRestore - tGrayDisplay, tEnd - t0);
    } else {
      const auto tEnd = millis();
      LOG_DBG("ERS", "Page render: prewarm=%lums bw_render=%lums display=%lums total=%lums", tPrewarm - t0,
              tBwRender - tPrewarm, tDisplay - tBwRender, tEnd - t0);
    }
  }
}

int EpubReaderActivity::clippingAtPoint(const Page& page, const int x, const int y) const {
  size_t firstChapterClip = 0;
  while (firstChapterClip < CLIPPINGS.clippingCount() &&
         CLIPPINGS.clippingAt(firstChapterClip)->spineIndex != currentSpineIndex) {
    ++firstChapterClip;
  }
  if (firstChapterClip == CLIPPINGS.clippingCount()) return -1;

  const auto pageLayout = readerPageLayout();
  const int fontId = SETTINGS.getReaderFontId();
  const uint32_t signature =
      readerRenderSpecSignature(effectiveRenderSpec(buildViewportWidth, buildViewportHeight, currentSpineIndex));
  uint16_t wordIndex = 0;
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const auto& block = line.getBlock();
    if (!block || !block->valid()) continue;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* text = block->wordText(i);
      if (!clippingText::hasVisibleText(text)) continue;
      const auto style = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
      const int width = renderer.getTextAdvanceX(clippingWordFont(renderer, fontId, *block, i), text, style,
                                                 block->getBlockStyle().characterSpacing);
      if (width <= 0) continue;
      const uint16_t index = wordIndex++;
      const Rect rect = clippingWordRect(renderer, fontId, line, i, pageLayout.top, pageLayout.left, width);
      if (x < rect.x || x >= rect.x + rect.width || y < rect.y || y >= rect.y + rect.height) continue;
      const auto range = block->wordSourceRange(i);
      for (size_t j = firstChapterClip; j < CLIPPINGS.clippingCount(); ++j) {
        if (clippingContainsWord(*CLIPPINGS.clippingAt(j), currentSpineIndex, section->currentPage, section->pageCount,
                                 signature, index, range.start, range.end))
          return static_cast<int>(j);
      }
    }
  }
  return -1;
}

void EpubReaderActivity::drawClippingHighlights(const Page& page, const int fontId, const int orientedMarginTop,
                                                const int orientedMarginLeft) const {
  if (!section || !CLIPPINGS.hasClippings() || section->currentPage < 0 || section->currentPage >= section->pageCount) {
    return;
  }

  uint32_t firstSourceOffset = UINT32_MAX;
  uint32_t lastSourceOffset = 0;
  bool needsWordIndex = false;
  // Stores retain save order, so other chapters can occur inside this interval.
  size_t firstChapterClip = 0;
  size_t lastChapterClip = 0;
  size_t chapterClippings = 0;
  for (size_t i = 0; i < CLIPPINGS.clippingCount(); ++i) {
    const Clipping& clipping = *CLIPPINGS.clippingAt(i);
    if (clipping.spineIndex != currentSpineIndex) continue;
    if (!chapterClippings) firstChapterClip = i;
    lastChapterClip = i;
    ++chapterClippings;
    if (clipping.startOffset == UINT32_MAX || clipping.endOffset == UINT32_MAX) {
      needsWordIndex = true;
    } else {
      firstSourceOffset = std::min(firstSourceOffset, clipping.startOffset);
      lastSourceOffset = std::max(lastSourceOffset, clipping.endOffset);
    }
  }
  if (!chapterClippings) return;

  const auto started = millis();
  size_t highlightedWords = 0;
  const uint16_t currentPage = static_cast<uint16_t>(section->currentPage);
  const uint32_t layoutSignature =
      readerRenderSpecSignature(effectiveRenderSpec(buildViewportWidth, buildViewportHeight, currentSpineIndex));
  const auto isHighlighted = [&](const uint16_t wordIndex, const TextBlock::SourceRange range) {
    if (!needsWordIndex &&
        (range.start == UINT32_MAX || range.end <= firstSourceOffset || range.start >= lastSourceOffset))
      return false;
    for (size_t index = firstChapterClip; index <= lastChapterClip; ++index) {
      const Clipping& clipping = *CLIPPINGS.clippingAt(index);
      if (clippingContainsWord(clipping, static_cast<uint16_t>(currentSpineIndex), currentPage, section->pageCount,
                               layoutSignature, wordIndex, range.start, range.end))
        return true;
    }
    return false;
  };

  const auto fillHighlight = [&](const int x, const int y, const int width, const int height) {
    if (BoardConfig::isEegoA4() && renderer.getRenderMode() != GfxRenderer::BW) {
      // Gray planes start at zero and use set bits for ink, opposite to B/W.
      for (int py = y + (y & 1); py < y + height; py += 2) {
        for (int px = x + (x & 1); px < x + width; px += 2) renderer.drawPixel(px, py, false);
      }
    } else {
      renderer.fillRectDither(x, y, width, height, Color::LightGray);
    }
  };

  uint16_t pageWordIndex = 0;
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const auto& block = line.getBlock();
    if (!block || !block->valid()) continue;
    bool hasPreviousHighlight = false;
    int previousHighlightX = 0;
    int previousHighlightWidth = 0;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* text = block->wordText(i);
      if (!clippingText::hasVisibleText(text)) continue;
      const bool highlighted = isHighlighted(pageWordIndex, block->wordSourceRange(i));
      // Portable clips use source offsets. Measure an adjacent word to preserve
      // gap filling across zero-width words, or any word a legacy clip must count.
      if (!highlighted && !needsWordIndex && !hasPreviousHighlight) continue;
      const auto style = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
      int width = renderer.getTextAdvanceX(clippingWordFont(renderer, fontId, *block, i), text, style,
                                           block->getBlockStyle().characterSpacing);
      if (width <= 0) continue;
      ++pageWordIndex;
      if (!highlighted) {
        hasPreviousHighlight = false;
        continue;
      }

      const Rect rect = clippingWordRect(renderer, fontId, line, i, orientedMarginTop, orientedMarginLeft, width);
      const int x = rect.x;
      const int y = rect.y;
      width = rect.width;
      if (width > 0) {
        const int highlightRight = x + width;
        const int previousHighlightRight = previousHighlightX + previousHighlightWidth;
        if (hasPreviousHighlight && previousHighlightRight < x) {
          fillHighlight(previousHighlightRight, y, x - previousHighlightRight, renderer.getLineHeight(fontId));
        } else if (hasPreviousHighlight && highlightRight < previousHighlightX) {
          fillHighlight(highlightRight, y, previousHighlightX - highlightRight, renderer.getLineHeight(fontId));
        }
        fillHighlight(x, y, width, renderer.getLineHeight(fontId));
        previousHighlightX = x;
        previousHighlightWidth = width;
        hasPreviousHighlight = true;
        ++highlightedWords;
      } else {
        hasPreviousHighlight = false;
      }
    }
  }
  LOG_DBG("CLIP", "Highlight pass: chapter_clips=%u highlighted_words=%u time=%lums",
          static_cast<unsigned>(chapterClippings), static_cast<unsigned>(highlightedWords), millis() - started);
}

void EpubReaderActivity::renderStatusBar() {
  if (SETTINGS.tapToHideStatusBar && !statusBarsVisible.load()) return;
  const int currentPage = section ? section->currentPage + 1 : 1;
  const float pageCount = section ? section->estimatedTotalPages() : 1;
  const float sectionChapterProg = (pageCount > 0) ? (static_cast<float>(currentPage) / pageCount) : 0;
  const float bookProgress = epub ? (epub->readerProgress(currentSpineIndex, sectionChapterProg) * 100) : 0;

  if (SETTINGS.readerBarsEnabled) {
    const bool needsChapter = SETTINGS.readerTopBar.contains(ReaderBarItem::ChapterTitle) ||
                              SETTINGS.readerBottomBar.contains(ReaderBarItem::ChapterTitle);
    if (needsChapter && barChapterSpine != currentSpineIndex) {
      barChapterTitle[0] = '\0';
      if (epub) {
        const int toc = epub->getTocIndexForSpineIndex(currentSpineIndex);
        if (toc >= 0) {
          const auto entry = epub->getTocItem(toc);
          const size_t bytes = std::min(entry.title.size(), sizeof(barChapterTitle) - 1);
          const size_t end = utf8SafeTruncateBuffer(entry.title.data(), bytes);
          memcpy(barChapterTitle, entry.title.data(), end);
          barChapterTitle[end] = '\0';
        }
      }
      barChapterSpine = currentSpineIndex;
    }
    const char* bookTitle = epub ? epub->getTitle().c_str() : "";
    const char* chapterTitle = barChapterTitle[0] ? barChapterTitle : tr(STR_UNNAMED);
    char transient[96]{};
    const bool hasTitle = needsChapter || SETTINGS.readerTopBar.contains(ReaderBarItem::BookTitle) ||
                          SETTINGS.readerBottomBar.contains(ReaderBarItem::BookTitle);
    const auto note = linkNoteTitle.draw(hasTitle, bleturner::linkNote());
    if (note == bleturner::LinkNote::Connected) {
      const auto peer = bleturner::linked();
      snprintf(transient, sizeof(transient), tr(STR_BT_CONNECTED_TO), peer.name[0] ? peer.name : peer.addr);
    } else if (note != bleturner::LinkNote::None) {
      const char* label = note == bleturner::LinkNote::LowMemory    ? tr(STR_BT_LOW_MEMORY)
                          : note == bleturner::LinkNote::Connecting ? tr(STR_BT_CONNECTING)
                                                                    : tr(STR_BT_FAILED);
      snprintf(transient, sizeof(transient), "%s", label);
    } else if (automaticPageTurnActive) {
      snprintf(transient, sizeof(transient), "%s%lus", tr(STR_AUTO_TURN_ENABLED), pageTurnDuration / 1000UL);
    }
    const char* overrideTitle = transient[0] ? transient : nullptr;
    const auto transientBar =
        transientReaderBar(SETTINGS.readerTopBar, SETTINGS.readerBottomBar, automaticPageTurnActive);
    char bookTime[32] = "-";
    char sectionTime[32] = "-";
    char chapterTime[32] = "-";
    const bool wantsBookTime = SETTINGS.readerTopBar.contains(ReaderBarItem::TimeLeftBook) ||
                               SETTINGS.readerBottomBar.contains(ReaderBarItem::TimeLeftBook);
    const bool wantsSectionTime = SETTINGS.readerTopBar.contains(ReaderBarItem::TimeLeftSection) ||
                                  SETTINGS.readerBottomBar.contains(ReaderBarItem::TimeLeftSection);
    const auto formatTime = [](uint32_t seconds, char* output, size_t size) {
      if (!seconds || size < 2) return;
      output[0] = '~';
      BookReadingStats::formatDuration(seconds, output + 1, size - 1);
      output[utf8SafeTruncateBuffer(output, static_cast<int>(strlen(output)))] = '\0';
    };
    if (wantsBookTime && section)
      formatTime(readingStats.bookTimeLeft(getProgressBasisPoints()), bookTime, sizeof(bookTime));
    if (wantsSectionTime && section && !section->isBuilding() && !section->isPartial())
      formatTime(readingStats.sectionTimeLeft(currentPage, section->pageCount), sectionTime, sizeof(sectionTime));
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_TIME)
    const bool wantsChapterTime = SETTINGS.readerTopBar.contains(ReaderBarItem::TimeLeftChapter) ||
                                  SETTINGS.readerBottomBar.contains(ReaderBarItem::TimeLeftChapter);
    if (wantsChapterTime && epub && section && !section->isBuilding() && !section->isPartial()) {
      if (chapterTimeSpine != currentSpineIndex) {
        chapterTimeExtentValid = chaptertime::extent(*epub, currentSpineIndex, chapterTimeExtent);
        chapterTimeSpine = currentSpineIndex;
      }
      int remaining = 0;
      if (chapterTimeExtentValid &&
          chaptertime::remainingPages(chapterTimeExtent, currentPage, section->pageCount, remaining))
        formatTime(readingStats.sectionTimeLeft(currentPage, currentPage + remaining), chapterTime,
                   sizeof(chapterTime));
    }
#endif
    uint32_t stablePage = 0, stablePages = 0;
    if (epub && section && section->currentPage >= 0 && pageCount > 0 &&
        (SETTINGS.readerTopBar.contains(ReaderBarItem::StablePages) ||
         SETTINGS.readerBottomBar.contains(ReaderBarItem::StablePages))) {
      epub->getReferencePages().resolve(currentSpineIndex, section->currentPage / pageCount, stablePage, stablePages);
    }
    readerbars::draw(renderer, SETTINGS.readerTopBar, ReaderBarPosition::Top, bookProgress, currentPage, pageCount,
                     section ? section->isBuilding() : false, bookTitle, chapterTitle, false,
                     transientBar == ReaderBarPosition::Top ? overrideTitle : nullptr, bookTime, sectionTime,
                     chapterTime, stablePage, stablePages);
    readerbars::draw(renderer, SETTINGS.readerBottomBar, ReaderBarPosition::Bottom, bookProgress, currentPage,
                     pageCount, section ? section->isBuilding() : false, bookTitle, chapterTitle, currentPageBookmarked,
                     transientBar == ReaderBarPosition::Bottom ? overrideTitle : nullptr, bookTime, sectionTime,
                     chapterTime, stablePage, stablePages);
    return;
  }

  std::string title;
  int textYOffset = 0;
  const auto sb = SETTINGS.statusBarSpec();

  const auto note = linkNoteTitle.draw(sb.showsTitle(), bleturner::linkNote());
  if (note == bleturner::LinkNote::Connected) {
    const auto peer = bleturner::linked();
    char connected[64];
    snprintf(connected, sizeof(connected), tr(STR_BT_CONNECTED_TO), peer.name[0] != '\0' ? peer.name : peer.addr);
    title = connected;
  } else if (note == bleturner::LinkNote::LowMemory) {
    title = tr(STR_BT_LOW_MEMORY);
  } else if (note != bleturner::LinkNote::None) {
    title = note == bleturner::LinkNote::Connecting ? tr(STR_BT_CONNECTING) : tr(STR_BT_FAILED);
  } else if (automaticPageTurnActive) {
    title = tr(STR_AUTO_TURN_ENABLED) + std::to_string(pageTurnDuration / 1000UL) + "s";
    const uint8_t statusBarHeight = UITheme::getInstance().getStatusBarHeight();
    if (statusBarHeight == 0 || statusBarHeight == UITheme::getInstance().getProgressBarHeight()) {
      textYOffset += UITheme::getInstance().getMetrics().statusBarVerticalMargin;
    }
  } else if (sb.titleMode == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE) {
    title = tr(STR_UNNAMED);
    if (epub) {
      const int tocIndex = epub->getTocIndexForSpineIndex(currentSpineIndex);
      if (tocIndex != -1) {
        const auto tocItem = epub->getTocItem(tocIndex);
        title = tocItem.title;
      }
    }
  } else if (sb.titleMode == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE) {
    title = epub ? epub->getTitle() : "";
  }

  GUI.drawStatusBar(renderer, bookProgress, currentPage, pageCount, title, 0, textYOffset, true, currentPageBookmarked,
                    section ? section->isBuilding() : false);
}

// ---------------------------------------------------------------------------
// Toolbar reader menu
// ---------------------------------------------------------------------------

namespace {
constexpr StrId kTextRowNames[] = {
    StrId::STR_FONT,          StrId::STR_FONT_SIZE,  StrId::STR_LINE_SPACING,           StrId::STR_PARA_ALIGNMENT,
    StrId::STR_FOCUS_READING, StrId::STR_GUIDE_DOTS, StrId::STR_PUBLISHER_PAGE_NUMBERS, StrId::STR_RULED_LINES,
    StrId::STR_TEXT_DARKNESS};
constexpr StrId kDarknessLevels[] = {StrId::STR_NORMAL, StrId::STR_DARK, StrId::STR_DARKER};
constexpr StrId kRulingShades[] = {StrId::STR_STATE_OFF, StrId::STR_LIGHT, StrId::STR_MEDIUM, StrId::STR_DARK};
constexpr StrId kAlignIds[] = {StrId::STR_JUSTIFY, StrId::STR_ALIGN_LEFT, StrId::STR_CENTER, StrId::STR_ALIGN_RIGHT,
                               StrId::STR_BOOK_S_STYLE};
constexpr int kTextRowCount = static_cast<int>(std::size(kTextRowNames));
static_assert(std::size(kAlignIds) == CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT, "alignment labels");
}  // namespace

bool EpubReaderActivity::usesToolbarMenu() const {
  // Both board classes drive the same chrome: touch through the FreeInkUI tap
  // targets, buttons through the focused-tool pill and the panel cursor.
  return SETTINGS.readerMenuStyle == CrossPointSettings::READER_MENU_TOOLBAR;
}

std::string EpubReaderActivity::currentChapterTitle() const {
  if (!epub) return "";
  const int tocIndex = epub->getTocIndexForSpineIndex(currentSpineIndex);
  if (tocIndex != -1) {
    return epub->getTocItem(tocIndex).title;
  }
  return tr(STR_UNNAMED);
}

std::string EpubReaderActivity::textRowName(int row) const {
  return row >= 0 && row < kTextRowCount ? I18N.get(kTextRowNames[row]) : "";
}

std::string EpubReaderActivity::textRowValue(int row) const {
  static constexpr StrId kFamily[] = {StrId::STR_NOTO_SANS};
  switch (row) {
    case 0:
      if (SETTINGS.sdFontFamilyName[0] != '\0') return SETTINGS.sdFontFamilyName;
      return I18N.get(kFamily[SETTINGS.fontFamily % CrossPointSettings::FONT_FAMILY_COUNT]);
    case 1:
      return std::to_string(SETTINGS.fontPointSize) + " pt";
    case 2: {
      char text[24];
      snprintf(text, sizeof(text), tr(STR_PERCENT_VALUE_FORMAT), static_cast<unsigned>(SETTINGS.lineHeightPercent));
      return text;
    }
    case 3:
      return I18N.get(kAlignIds[SETTINGS.paragraphAlignment % CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT]);
    case 8:
      return I18N.get(kDarknessLevels[SETTINGS.textDarkness <= 2 ? SETTINGS.textDarkness : 0]);
    case 7:
      return I18N.get(kRulingShades[SETTINGS.ruledLines <= 3 ? SETTINGS.ruledLines : 0]);
    default:
      return "";
  }
}

// Live apply: persist, re-paginate, and let renderBook() redraw the page with
// the open panel back on top -- the book itself is the preview.
void EpubReaderActivity::applyTextSettingLive() {
  applyReaderTextSettings();
  discardOverlayPage();  // the stored page is laid out with the old settings
  requestUpdate();
}

// Text-panel pickers apply each confirmed selection to the page under the sheet.
void EpubReaderActivity::showTextRowPopup(const int row) {
  switch (row) {
    case 1: {
      // The point sizes the active family actually ships.
      const auto sizes = readerFontPointSizes(&sdFontSystem.registry(), SETTINGS.sdFontFamilyName);
      if (sizes.empty()) return;
      std::vector<std::string> labels;
      labels.reserve(sizes.size());
      for (const uint8_t size : sizes) labels.push_back(std::to_string(size) + " pt");
      const uint8_t cur = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
      int curIdx = 0;
      for (size_t i = 0; i < sizes.size(); ++i) {
        if (sizes[i] == cur) curIdx = static_cast<int>(i);
      }
      overlayPopup.show(StrId::STR_FONT_SIZE, labels, curIdx, [this, sizes](int idx) {
        if (idx < 0 || idx >= static_cast<int>(sizes.size())) return;
        SETTINGS.fontPointSize = sizes[idx];
        applyTextSettingLive();
      });
      break;
    }
    case 2: {
      auto picker = makeUniqueNoThrow<IntervalSelectionActivity>(
          renderer, mappedInput, "ReaderLineSpacing", StrId::STR_LINE_SPACING, SETTINGS.lineHeightPercent,
          readerlinespacing::MIN_PERCENT, readerlinespacing::MAX_PERCENT, 1, 5, StrId::STR_PERCENT_VALUE_FORMAT, true);
      if (!picker) {
        LOG_ERR("READER", "Could not allocate line spacing picker");
        return;
      }
      {
        RenderLock lock;
        settleOverlayRefresh();
        discardOverlayPage();
        mappedInput.resetHomeButtonInput();
        overlay = Overlay::None;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
        const auto* selected = std::get_if<IntervalResult>(&result.data);
        if (!result.isCancelled && selected && readerlinespacing::valid(selected->value)) {
          applyReaderTextSettings(static_cast<uint8_t>(selected->value));
        }
        {
          RenderLock lock;
          overlay = Overlay::Text;
        }
        requestUpdate();
      });
      return;
    }
    case 8:
      overlayPopup.show(StrId::STR_TEXT_DARKNESS, kDarknessLevels, static_cast<int>(std::size(kDarknessLevels)),
                        SETTINGS.textDarkness <= 2 ? SETTINGS.textDarkness : 0, [this](int idx) {
                          SETTINGS.textDarkness = static_cast<uint8_t>(idx);
                          saveBookReaderSettings();
                          discardOverlayPage();
                          requestUpdate();
                        });
      break;
    case 7:
      overlayPopup.show(StrId::STR_RULED_LINES, kRulingShades, static_cast<int>(std::size(kRulingShades)),
                        SETTINGS.ruledLines <= 3 ? SETTINGS.ruledLines : 0, [this](int idx) {
                          SETTINGS.ruledLines = static_cast<uint8_t>(idx);
                          applyTextSettingLive();
                        });
      break;
    case 3:
      overlayPopup.show(StrId::STR_PARA_ALIGNMENT, kAlignIds, static_cast<int>(std::size(kAlignIds)),
                        SETTINGS.paragraphAlignment % CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT, [this](int idx) {
                          SETTINGS.paragraphAlignment = static_cast<uint8_t>(idx);
                          applyTextSettingLive();
                        });
      break;
    default:
      return;
  }
  paintOverlayPopup();
}

void EpubReaderActivity::discardOverlayPage() {
  if (!overlayPageStored) return;
  renderer.discardStoredBwBuffer();
  overlayPageStored = false;
}

// Push freshly painted overlay chrome. Where the panel supports it the refresh
// is fired deferred: the loop keeps polling input while the waveform runs, so
// the chrome answers taps and buttons the moment it is visible instead of only
// after a blocking displayBuffer() returns. Caller must hold the RenderLock.
void EpubReaderActivity::pushOverlayRefresh() {
  if (renderer.supportsAsyncRefresh()) {
    renderer.displayBufferAsync(HalDisplay::FAST_REFRESH);
    overlayRefreshPending = true;
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

// Wait out a pending deferred overlay refresh and reseed the panel's
// differential baseline from the framebuffer: the shadow-free async path skips
// the post-refresh resync, so without this the next FAST diff would run
// against the frame from before the chrome and leave stale pixels on the
// glass. Caller must hold the RenderLock.
void EpubReaderActivity::settleOverlayRefresh() {
  if (!overlayRefreshPending) return;
  overlayRefreshPending = false;
  renderer.cleanupGrayscaleWithFrameBuffer();  // waits, then reseeds the baseline
}

void EpubReaderActivity::openFontFamilyPicker(bool returnToTextPanel) {
  {
    RenderLock lock;
    if (!returnToTextPanel && !section) return;
    readingStats.pause();
    mappedInput.resetHomeButtonInput();
    overlay = Overlay::None;
    overlayPopup.dismiss();
    discardOverlayPage();
    settleOverlayRefresh();
  }
  auto picker = makeUniqueNoThrow<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),
                                                        TextSettingsActivity::Tab::Family);
  if (!picker) {
    LOG_ERR("READER", "OOM: font picker");
    if (returnToTextPanel) {
      RenderLock lock;
      overlay = Overlay::Text;
      panelIndex = 0;
      if (toolbarUi) toolbarUi->begin();
    }
    pendingFontPickerMemoryError.store(true);
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(picker), [this, returnToTextPanel](const ActivityResult&) {
    applyReaderTextSettings();
    if (returnToTextPanel) {
      RenderLock lock;
      overlay = Overlay::Text;
      panelIndex = 0;
      if (toolbarUi) toolbarUi->begin();
    }
    requestUpdate();
  });
}

void EpubReaderActivity::openOverlay(Overlay target) {
  Overlay previous = Overlay::None;
  {
    RenderLock lock;
    previous = overlay;
    overlay = target;
    readingStats.pause();
  }
  mappedInput.resetHomeButtonInput();
  if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
  if (previous == Overlay::None) toolbarUi->begin();
  // Buttons show a cursor from the start; touch boards only once a button moves it.
  panelCursorShown = !mappedInput.hasTouch();
  switch (target) {
    case Overlay::Toolbar:
      focusedTool = 0;
      break;
    case Overlay::Contents: {
      RenderLock lock;
      panelIndex = currentTocIndex();
      // Fresh viewport opening on the current chapter, cursor shown or not.
      toolbarUi->nav().reset(panelIndex);
      toolbarUi->nav().top = panelIndex;
      break;
    }
    case Overlay::Text:
      panelIndex = 0;
      toolbarUi->nav().reset();
      break;
    case Overlay::More:
      panelIndex = 0;
      buildMoreActions();
      toolbarUi->nav().reset();
      break;
    default:
      break;
  }
  panelHoldJumped = false;

  // The page is already on screen and still in the framebuffer, so paint the
  // chrome straight onto it and push one refresh. requestUpdate() would
  // re-render the whole page first: slow, and visibly wrong, since that repaint
  // lands before the overlay does.
  //
  // Refresh mode: FAST for every overlay paint, first open included. The AA
  // pass only grays glyph edges, and residue a FAST differential leaves under
  // the sheet has not shown in practice; it also self-heals on the
  // Xteink-class panels, whose close path re-renders the page. If text or
  // images ever visibly ghost through the chrome, restore a HALF cleanup on
  // the first open (see #2190 for the mechanism).
  if (section && !pageBufferStale) {
    // Serialize against the render task: renderBook may be mid-page (status
    // bar included) in the shared framebuffer, and painting the chrome from
    // the loop task at the same time interleaves the two frames.
    RenderLock lock;
    settleOverlayRefresh();
    if (previous == Overlay::None) {
      // Snapshot the clean page so stepping back from a panel to the toolbar
      // (and closing, where supported) can restore it without a re-render.
      overlayPageStored = renderer.storeBwBuffer();
    } else if (overlayPageStored) {
      // Overlay -> overlay: wipe the previous chrome (toolbar header, sheet,
      // progress row) back to the clean page so none of it shows around or
      // through the new sheet; re-store for the next transition. No baseline
      // resync: the glass still shows the old chrome, and the differential
      // must keep diffing against it to erase it.
      renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
      overlayPageStored = renderer.storeBwBuffer();
    }
    renderOverlay();
    pushOverlayRefresh();
  } else {
    requestUpdate();  // no page in the framebuffer: renderBook() draws the overlay once it is
  }
}

// Grayscale panels re-render to restore AA; other boards restore the B/W snapshot.
void EpubReaderActivity::closeOverlayToPage() {
  mappedInput.resetHomeButtonInput();
  overlay = Overlay::None;
  overlayPopup.dismiss();  // an option picker cannot outlive its panel
  toolbarUi.reset();       // ~1 KB of interaction table + props, only needed while open
  if (BoardConfig::isEegoA4()) pagesUntilFullRefresh = 1;
  if (!xteinkClassPanel() && overlayPageStored) {
    RenderLock lock;  // the render task shares the framebuffer
    settleOverlayRefresh();
    // No baseline resync: the glass shows the chrome, and erasing it needs
    // the differential to keep diffing against the last pushed frame.
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    overlayPageStored = false;
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    readingStats.onRender(ReadingStatsFrame::Page);
    return;
  }
  discardOverlayPage();
  requestUpdate();  // redraw the clean page
}

void EpubReaderActivity::renderOverlay() {
  if (!epub || !section || !toolbarUi) return;

  ReaderToolbarUi::Model model;
  // The toolbar's tool pill is the button-navigation cursor: tap-first (same
  // convention as the panel lists), it only shows once a button has moved it.
  // Panels override below: there the pill marks the open panel on every board.
  model.activeTool = (overlay == Overlay::Toolbar && !panelCursorShown) ? -1 : focusedTool;
  // Strings the model points at live here until render() returns.
  std::string chapterTitle, pageInfo;

  if (overlay == Overlay::Toolbar) {
    chapterTitle = currentChapterTitle();
    const int pageCount = section->estimatedTotalPages();
    const float chapterProgress =
        pageCount > 0 ? static_cast<float>(section->currentPage + 1) / static_cast<float>(pageCount) : 0.0f;
    const float bookProgress = epub->readerProgress(currentSpineIndex, chapterProgress);
    pageInfo = std::to_string(section->currentPage + 1) + "/" + std::to_string(pageCount) + "   " +
               std::to_string(clampPercent(static_cast<int>(bookProgress * 100.0f + 0.5f))) + "%";
    model.chapterTitle = chapterTitle.c_str();
    model.pageInfo = pageInfo.c_str();
    model.progressPermille = static_cast<int>(bookProgress * 1000.0f + 0.5f);
    toolbarUi->setModel(model);
    toolbarUi->render();
    return;
  }

  // Panels (Contents / Text / More): a bottom sheet over the page.
  model.panel = true;
  if (!mappedInput.hasTouch()) {
    model.denseRows = true;
  }
  // Tap-first: the cursor is only drawn once a button has moved it, so a
  // tapped row does not stay inverted after its action.
  model.selectedIndex = panelCursorShown ? panelIndex : -1;
  if (overlay == Overlay::Contents) {
    model.panelTitle = tr(STR_TOOL_CONTENTS);
    model.itemCount = epub->getTocItemsCount();
    model.rowText = [this](int i) {
      const auto item = epub->getTocItem(i);
      const int depth = item.level > 1 ? (item.level - 1) * 2 : 0;
      return std::string(depth, ' ') + item.title;
    };
  } else if (overlay == Overlay::Text) {
    model.panelTitle = tr(STR_TOOL_TEXT);
    model.itemCount = kTextRowCount;
    model.rowText = [this](int i) { return textRowName(i); };
    model.rowValue = [this](int i) { return textRowValue(i); };
    model.rowCheckbox = [](void*, int i, freeink::ui::ListItem& item) {
      if (i == 4) GUI.setCheckboxRow(item, SETTINGS.focusReadingEnabled);
      if (i == 5) GUI.setCheckboxRow(item, SETTINGS.guideReadingEnabled);
      if (i == 6) GUI.setCheckboxRow(item, SETTINGS.publisherPageNumbers);
    };
  } else {
    model.panelTitle = tr(STR_TOOL_MORE);
    model.itemCount = static_cast<int>(moreItems.size());
    model.rowText = [this](int i) { return moreRowName(i); };
    model.rowValue = [this](int i) { return moreRowValue(i); };
    model.rowCheckboxContext = this;
    model.rowCheckbox = [](void* ctx, int i, freeink::ui::ListItem& item) {
      const auto* self = static_cast<EpubReaderActivity*>(ctx);
      using MA = EpubReaderMenuActivity::MenuAction;
      const auto action = self->moreItems[i].action;
      if (action == MA::NIGHT_MODE) GUI.setCheckboxRow(item, SETTINGS.screenInverted);
      if (action == MA::BLUETOOTH) GUI.setCheckboxRow(item, SETTINGS.ble.enabled);
      if (action == MA::FRONTLIGHT) GUI.setCheckboxRow(item, Frontlight.isOn());
    };
  }
  toolbarUi->setModel(model);
  toolbarUi->render();
}

void EpubReaderActivity::handleOverlayInput() {
  if (!toolbarUi) return;

  // A modal option picker over the panel owns all input while open.
  if (overlayPopup.isActive()) {
    overlayPopup.handleInput(mappedInput, [this] {
      if (overlayPopup.isActive()) {
        paintOverlayPopup();  // highlight moved
        return;
      }
      // Dismissed or selected: erase the dialog -- clean page back, then the
      // panel over it (the dialog can overhang the sheet onto the page).
      RenderLock lock;
      settleOverlayRefresh();
      if (overlayPageStored) {
        renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
        overlayPageStored = renderer.storeBwBuffer();
        renderOverlay();
        pushOverlayRefresh();
      } else {
        requestUpdate();
      }
    });
    return;
  }
  const auto fastRedraw = [this] {
    RenderLock lock;  // the render task shares the framebuffer
    settleOverlayRefresh();
    renderOverlay();
    pushOverlayRefresh();
  };

  // Jump to another spine item (chapter arrow). The overlay stays up and is
  // re-drawn over the new page by renderBook().
  const auto gotoSpine = [this](int target) {
    const int spineCount = epub->getSpineItemsCount();
    target = std::clamp(target, 0, spineCount - 1);
    if (target != currentSpineIndex) {
      RenderLock lock;
      clearDeferredReposition();
      nextPageNumber = 0;
      currentSpineIndex = target;
      section.reset();
    }
    requestUpdate();
  };
  const auto toolOverlay = [](int tool) {
    return tool == 0 ? Overlay::Contents : (tool == 1 ? Overlay::Text : Overlay::More);
  };

  // Touch first: FreeInkUI routes the frame against the tap targets the last
  // render registered and hands back the action it mapped to.
  const auto routed = toolbarUi->route(mappedInput);

  // --- Toolbar ---
  if (overlay == Overlay::Toolbar) {
    switch (routed.event) {
      case ReaderToolbarUi::Event::Dismiss:
        closeOverlayToPage();
        return;
      case ReaderToolbarUi::Event::Tool:
        focusedTool = routed.value;
        openOverlay(toolOverlay(focusedTool));
        return;
      case ReaderToolbarUi::Event::PrevChapter:
        gotoSpine(currentSpineIndex - 1);
        return;
      case ReaderToolbarUi::Event::NextChapter:
        gotoSpine(currentSpineIndex + 1);
        return;
      case ReaderToolbarUi::Event::Scrub:
        jumpToPercent(routed.permille * 10);
        return;
      default:
        break;
    }
    if (routed.routed) return;  // a touch frame the chrome consumed (or dead space)

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      closeOverlayToPage();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      focusedTool = (focusedTool + 2) % 3;
      panelCursorShown = true;
      fastRedraw();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      focusedTool = (focusedTool + 1) % 3;
      panelCursorShown = true;
      fastRedraw();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      openOverlay(toolOverlay(focusedTool));
      return;
    }
    const bool prev = mappedInput.wasReleased(MappedInputManager::Button::Up);
    const bool next = mappedInput.wasReleased(MappedInputManager::Button::Down);
    if (prev || next) {
      gotoSpine(currentSpineIndex + (next ? 1 : -1));
    }
    return;
  }

  // --- Panels (Contents / Text / More) ---
  const int count = overlay == Overlay::Contents ? epub->getTocItemsCount()
                    : overlay == Overlay::Text   ? kTextRowCount
                                                 : static_cast<int>(moreItems.size());
  const int pageRows = std::max(1, toolbarUi->visibleRows());

  // Activate the highlighted row: change a value / jump to a chapter / run an
  // action. Shared by the Confirm button and a row tap.
  const auto activateRow = [this, count, &fastRedraw] {
    if (panelIndex < 0 || panelIndex >= count) return;
    if (overlay == Overlay::Text) {
      if (panelIndex == 0) {
        openFontFamilyPicker(true);
      } else if (panelIndex == 6) {
        SETTINGS.publisherPageNumbers = !SETTINGS.publisherPageNumbers;
        applyTextSettingLive();
      } else if (panelIndex == 4 || panelIndex == 5) {
        auto& setting = panelIndex == 4 ? SETTINGS.focusReadingEnabled : SETTINGS.guideReadingEnabled;
        setting = !setting;
        applyTextSettingLive();
      } else {
        // Open the selected text control.
        showTextRowPopup(panelIndex);
      }
    } else if (overlay == Overlay::Contents) {
      const auto item = epub->getTocItem(panelIndex);
      if (item.spineIndex != -1) {
        RenderLock lock;
        clearDeferredReposition();
        currentSpineIndex = item.spineIndex;
        pendingAnchor = item.anchor;
        nextPageNumber = 0;
        section.reset();
      }
      mappedInput.resetHomeButtonInput();
      overlay = Overlay::None;
      discardOverlayPage();
      requestUpdate();
    } else if (overlay == Overlay::More) {
      activateMoreRow(panelIndex);
    }
  };

  // Steps up to the toolbar -- the Back button and a tap on the page above
  // the sheet.
  const auto dismissPanel = [this, &fastRedraw] {
    overlay = Overlay::Toolbar;
    // Restore the snapshotted page under the toolbar instead of re-rendering
    // it (2+ refreshes -> one FAST). Re-store right away so another panel
    // round-trip can restore again.
    if (overlayPageStored) {
      {
        RenderLock lock;  // the render task shares the framebuffer
        settleOverlayRefresh();
        // No baseline resync: the glass shows the panel, and erasing it needs
        // the differential to keep diffing against the last pushed frame.
        renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
        overlayPageStored = renderer.storeBwBuffer();
      }
      fastRedraw();  // takes its own RenderLock
      return;
    }
    requestUpdate();
  };

  // Pages the list by one screen of rows through the nav (measured page size,
  // no-op at the ends). A shown cursor rides along so the buttons continue
  // from what is visible; on touch boards only the viewport moves.
  const auto pageList = [this, count, pageRows, &fastRedraw](int direction) {
    if (count <= 0) return;
    const bool moved = toolbarUi->nav().scrollBy(direction * pageRows, count);
    if (panelCursorShown) {
      panelIndex = std::clamp(panelIndex + direction * pageRows, 0, count - 1);
      fastRedraw();
      return;
    }
    if (moved) fastRedraw();
  };

  switch (routed.event) {
    case ReaderToolbarUi::Event::Dismiss:
      dismissPanel();
      return;
    case ReaderToolbarUi::Event::Tool: {
      // Sheet-bottom tool switcher: hop straight to another panel.
      const Overlay target = toolOverlay(routed.value);
      if (target != overlay) {
        focusedTool = routed.value;
        openOverlay(target);
      }
      return;
    }
    case ReaderToolbarUi::Event::Row:
      // A tap on the right-edge strip pages the sheet instead (upper half =
      // previous page, lower half = next): swipes are unreliable on etched
      // glass, and a long contents list needs a fast way through.
      if (routed.x >= renderer.getScreenWidth() - 44) {
        pageList(routed.y >= renderer.getScreenHeight() - (renderer.getScreenHeight() * 62) / 200 ? 1 : -1);
        return;
      }
      panelIndex = routed.value;
      panelCursorShown = false;
      activateRow();
      return;
    default:
      break;
  }
  // Swipe up/down pages the list. Checked before the routed-frame return:
  // FUI routes every touch frame over the sheet, so a swipe's frames count as
  // routed (without dispatching -- too much travel for a tap) and the gesture
  // would otherwise never be seen.
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    pageList(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
    return;
  }
  if (routed.routed) return;  // consumed by the chrome (title band, dead space)

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    dismissPanel();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateRow();
    return;
  }

  // Up/Down (side) and Left/Right (front) move the cursor: a tap steps one
  // row, holding past PANEL_HOLD_MS jumps PANEL_HOLD_STEP rows in one go, which
  // is how you cross a hundreds-of-chapters contents list without a press per
  // row. The jump fires once on the hold and swallows the release that ends it,
  // so it never doubles up with the tap step.
  if (count > 0) {
    const bool up = mappedInput.isPressed(MappedInputManager::Button::Up) ||
                    mappedInput.isPressed(MappedInputManager::Button::Left);
    const bool down = mappedInput.isPressed(MappedInputManager::Button::Down) ||
                      mappedInput.isPressed(MappedInputManager::Button::Right);
    if (!panelHoldJumped && (up || down) && mappedInput.getHeldTime() >= PANEL_HOLD_MS) {
      const int step = down ? PANEL_HOLD_STEP : -PANEL_HOLD_STEP;
      panelIndex = std::clamp(panelIndex + step, 0, count - 1);
      panelHoldJumped = true;
      panelCursorShown = true;
      fastRedraw();
      return;
    }

    const bool releasedUp = mappedInput.wasReleased(MappedInputManager::Button::Up) ||
                            mappedInput.wasReleased(MappedInputManager::Button::Left);
    const bool releasedDown = mappedInput.wasReleased(MappedInputManager::Button::Down) ||
                              mappedInput.wasReleased(MappedInputManager::Button::Right);
    if (releasedUp || releasedDown) {
      if (!panelHoldJumped) {
        panelIndex = releasedUp ? ButtonNavigator::previousIndex(panelIndex, count)
                                : ButtonNavigator::nextIndex(panelIndex, count);
        panelCursorShown = true;
        fastRedraw();
      }
      panelHoldJumped = false;
    }
  }
}

// First paint of the option picker over the panel (and highlight repaints).
// The dialog draws over the current framebuffer without clearing; erasing it
// on dismissal is the popup gate's restore in handleOverlayInput().
void EpubReaderActivity::paintOverlayPopup() {
  RenderLock lock;
  settleOverlayRefresh();
  overlayPopup.render(renderer);
  pushOverlayRefresh();
}

void EpubReaderActivity::cycleFontFamily() {
  bool failed = false;
  {
    RenderLock lock;
    if (!section || !SETTINGS.bookReaderSettingsActive()) return;
    if (sdFontSystem.registryNeedsRefresh()) {
      pendingFontListRefresh.store(true);
      requestUpdate();
      return;
    }
    const auto previousFamily = SETTINGS.fontFamily;
    const auto previousSize = SETTINGS.fontPointSize;
    char previousName[sizeof(SETTINGS.sdFontFamilyName)];
    std::memcpy(previousName, SETTINGS.sdFontFamilyName, sizeof(previousName));
    if (!readerfontcycle::advance(SETTINGS.fontFamily, CrossPointSettings::BUILTIN_FONT_COUNT,
                                  SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName),
                                  sdFontSystem.registry().getFamilies()))
      return;
    char requestedName[sizeof(SETTINGS.sdFontFamilyName)];
    std::memcpy(requestedName, SETTINGS.sdFontFamilyName, sizeof(requestedName));
    readingStats.pause();
    pendingManualTurn = 0;
    pendingManualTurnTouch = false;
    rememberCurrentContentOffset();
    cachedSpineIndex = currentSpineIndex;
    cachedChapterTotalPageCount = section->pageCount;
    nextPageNumber = section->currentPage;
    section.reset();
    sdFontSystem.ensureLoaded(renderer);
    failed = sdFontSystem.registryNeedsRefresh() || std::strcmp(requestedName, SETTINGS.sdFontFamilyName) != 0 ||
             (requestedName[0] && !sdFontSystem.resolveFontId(requestedName, SETTINGS.fontPointSize));
    if (failed) {
      SETTINGS.fontFamily = previousFamily;
      SETTINGS.fontPointSize = previousSize;
      std::memcpy(SETTINGS.sdFontFamilyName, previousName, sizeof(previousName));
      sdFontSystem.ensureLoaded(renderer);
      SETTINGS.fontFamily = previousFamily;
      SETTINGS.fontPointSize = previousSize;
      std::memcpy(SETTINGS.sdFontFamilyName, previousName, sizeof(previousName));
    }
  }
  if (failed) {
    pendingFontCycleError.store(true);
  } else {
    saveBookReaderSettings();
    SETTINGS.saveToFile();
  }
  requestUpdate();
}

void EpubReaderActivity::applyReaderTextSettings(uint8_t lineHeightPercent) {
  {
    RenderLock lock;
    if (lineHeightPercent && SETTINGS.lineHeightPercent == lineHeightPercent) return;
    if (section) {
      rememberCurrentContentOffset();
      cachedSpineIndex = currentSpineIndex;
      cachedChapterTotalPageCount = section->pageCount;
      nextPageNumber = section->currentPage;
    }
    if (lineHeightPercent) SETTINGS.lineHeightPercent = lineHeightPercent;
    // Release the old parser and page table before settings serialization needs heap.
    section.reset();  // force re-pagination with the new settings
    renderRecovery.reset();
    showRenderRecoveryMessage = false;
  }
  saveBookReaderSettings();
  // (Re)load or unload the selected SD-card font for the current family/size.
  // The reader otherwise only loads SD fonts on book open, so without this an
  // in-reader font change wouldn't take effect until re-opening the book.
  // Locked because the render task can load or unload SD font variants too.
  RenderLock lock;
  sdFontSystem.ensureLoaded(renderer);
}

// The More panel carries everything the classic list menu offers except the
// two entries that have their own tool (chapters -> Contents, text -> Text).
void EpubReaderActivity::buildMoreActions() {
  using MA = EpubReaderMenuActivity::MenuAction;
  bool completionKnown = false;
  bool completed = false;
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION) && defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_PROMPT)
  {
    RenderLock lock;
    completionKnown = readingStats.completionStatus(completed);
  }
#endif
  EpubReaderMenuActivity::buildMenuItems(moreItems, !currentPageFootnotes.empty(), !cachedBookmarks.empty(),
                                         CLIPPINGS.hasClippings(), completionKnown, completed, isInReadFolder(bookPath),
                                         false, epub && epub->getReferencePages().pageCount() > 0);
  moreItems.erase(std::remove_if(moreItems.begin(), moreItems.end(),
                                 [](const auto& item) {
                                   return item.action == MA::SELECT_CHAPTER || item.action == MA::TEXT_SETTINGS;
                                 }),
                  moreItems.end());
}

std::string EpubReaderActivity::moreRowName(int row) const {
  return row >= 0 && row < static_cast<int>(moreItems.size()) ? I18N.get(moreItems[row].labelId) : "";
}

std::string EpubReaderActivity::moreRowValue(int row) const {
  using MA = EpubReaderMenuActivity::MenuAction;
  static constexpr StrId kOrient[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_ORIENTATION_INVERTED,
                                      StrId::STR_LANDSCAPE_CCW};
  static_assert(std::size(kOrient) == CrossPointSettings::ORIENTATION_COUNT, "orientation labels");
  if (row < 0 || row >= static_cast<int>(moreItems.size())) return "";
  switch (moreItems[row].action) {
    case MA::RENDER_MODE: {
      static constexpr StrId labels[] = {StrId::STR_RENDER_DEFAULT, StrId::STR_RENDER_BALANCED,
                                         StrId::STR_RENDER_LIGHT};
      return I18N.get(labels[static_cast<uint8_t>(normalizeEpubRenderMode(SETTINGS.epubRenderMode))]);
    }
    case MA::INDEXING_METHOD:
      return SETTINGS.indexingMethod == CrossPointSettings::INDEXING_FULL_SECTION ? tr(STR_INDEXING_FULL_SECTION)
                                                                                  : tr(STR_INDEXING_INCREMENTAL);
    case MA::ROTATE_SCREEN:
      return I18N.get(kOrient[SETTINGS.orientation % CrossPointSettings::ORIENTATION_COUNT]);
    case MA::AUTO_TURN_INTERVAL: {
      const auto saved = SETTINGS.bookAutoTurnSeconds();
      return std::to_string(saved ? saved : autoturn::DefaultSeconds) + "s";
    }
    case MA::AUTO_PAGE_TURN:
      if (automaticPageTurnActive && autoTurnOption == 0) return tr(STR_CUSTOM);
      return (!automaticPageTurnActive || autoTurnOption == 0 ||
              autoTurnOption >= static_cast<int>(std::size(PAGE_TURN_RATES)))
                 ? std::string(tr(STR_STATE_OFF))
                 : std::to_string(PAGE_TURN_RATES[autoTurnOption]);
    default:
      return "";
  }
}

void EpubReaderActivity::activateMoreRow(int row) {
  using MA = EpubReaderMenuActivity::MenuAction;
  if (row < 0 || row >= static_cast<int>(moreItems.size())) return;
  {
    RenderLock lock;  // several actions launch screens that paint the framebuffer
    settleOverlayRefresh();
  }
  const auto action = moreItems[row].action;
  // In-place toggles keep the panel open and re-render the page beneath it.
  switch (action) {
    case MA::ROTATE_SCREEN: {
      static constexpr StrId kOrientIds[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW,
                                             StrId::STR_ORIENTATION_INVERTED, StrId::STR_LANDSCAPE_CCW};
      static_assert(std::size(kOrientIds) == CrossPointSettings::ORIENTATION_COUNT, "orientation options");
      overlayPopup.show(StrId::STR_ORIENTATION, kOrientIds, static_cast<int>(std::size(kOrientIds)),
                        SETTINGS.orientation % CrossPointSettings::ORIENTATION_COUNT, [this](int idx) {
                          if (idx == SETTINGS.orientation) return;
                          applyOrientation(static_cast<uint8_t>(idx));
                          // The stored page is laid out for the old orientation.
                          discardOverlayPage();
                          requestUpdate();
                        });
      paintOverlayPopup();
      return;
    }
    case MA::AUTO_PAGE_TURN: {
      std::vector<std::string> labels;
      labels.reserve(std::size(PAGE_TURN_RATES));
      labels.emplace_back(tr(STR_STATE_OFF));
      for (size_t i = 1; i < std::size(PAGE_TURN_RATES); ++i) labels.push_back(std::to_string(PAGE_TURN_RATES[i]));
      overlayPopup.show(StrId::STR_AUTO_TURN_PAGES_PER_MIN, labels, autoTurnOption,
                        [this](int idx) { toggleAutoPageTurn(static_cast<uint8_t>(idx)); });
      paintOverlayPopup();
      return;
    }
    case MA::BLUETOOTH:
      EpubReaderMenuActivity::toggleBluetooth();
      {
        RenderLock lock;
        renderOverlay();
        pushOverlayRefresh();
      }
      return;
    case MA::NIGHT_MODE:
      SETTINGS.screenInverted = SETTINGS.screenInverted == 0 ? 1 : 0;
      SETTINGS.saveToFile();
      discardOverlayPage();
      requestUpdate();
      return;
    case MA::FRONTLIGHT: {
      const bool lightOn = !Frontlight.isOn();
      Frontlight.setOn(lightOn);
      SETTINGS.frontlightOn = lightOn ? 1 : 0;
      SETTINGS.saveToFile();
      {
        RenderLock lock;  // the render task shares the framebuffer
        renderOverlay();
        renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      }
      return;
    }
    default:
      break;
  }
  // Leaf actions open their own screen / perform the action; close the overlay first.
  mappedInput.resetHomeButtonInput();
  overlay = Overlay::None;
  if ((action == MA::GO_TO_PERCENT || action == MA::GO_TO_STABLE_PAGE) && overlayPageStored) {
    // The percent dialog is a popup over the current frame: wipe the toolbar
    // chrome back to the clean page first so the dialog draws over the page,
    // not the sheet. No refresh push — the dialog's first frame carries it.
    RenderLock lock;
    settleOverlayRefresh();
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    overlayPageStored = false;
  } else {
    discardOverlayPage();
  }
  if (action == MA::TOGGLE_BOOKMARK) {
    // No child activity here to trigger the re-render the list menu relies on:
    // show the same confirmation popup the long-press path does.
    addBookmark();
    showBookmarkMessage = true;
    bookmarkMessageTime = millis();
    requestUpdate();
    return;
  }
  onReaderMenuConfirm(action);
  // Child screens re-render the reader on Pop; GO_HOME/DELETE_CACHE leave the
  // reader entirely. In-place actions would otherwise leave the closed panel
  // on screen.
  if (action != MA::GO_HOME && action != MA::DELETE_CACHE) requestUpdate();
}

void EpubReaderActivity::navigateToHref(const std::string& hrefStr, const bool savePosition) {
  if (!epub) return;

  std::string anchor;
  const auto hashPos = hrefStr.find('#');
  if (hashPos != std::string::npos && hashPos + 1 < hrefStr.size()) {
    anchor = hrefStr.substr(hashPos + 1);
  }

  bool sameFile = !hrefStr.empty() && hrefStr[0] == '#';
  int targetSpineIndex = sameFile ? currentSpineIndex : epub->resolveHrefToSpineIndex(hrefStr, currentSpineIndex);

  if (targetSpineIndex < 0) {
    LOG_DBG("ERS", "Could not resolve href: %s", hrefStr.c_str());
    return;
  }

  if (savePosition) {
    // Full: drop the oldest entry so Back always returns from the newest jump.
    if (footnoteDepth == MAX_FOOTNOTE_DEPTH) {
      std::copy(savedPositions + 1, savedPositions + MAX_FOOTNOTE_DEPTH, savedPositions);
      footnoteDepth--;
    }
    // A child screen (menu, footnote list) may have released the section;
    // nextPageNumber then holds the page it was on.
    const int page = section ? section->currentPage : nextPageNumber;
    savedPositions[footnoteDepth] = {currentSpineIndex, page};
    footnoteDepth++;
    LOG_DBG("ERS", "Saved position [%d]: spine %d, page %d", footnoteDepth, currentSpineIndex, page);
  }

  {
    RenderLock lock;
    clearDeferredReposition();
    pendingAnchor = std::move(anchor);
    currentSpineIndex = targetSpineIndex;
    nextPageNumber = 0;
    section.reset();
  }
  requestUpdate();
  LOG_DBG("ERS", "Navigated to spine %d for href: %s", targetSpineIndex, hrefStr.c_str());
}

void EpubReaderActivity::saveLinkStack() const {
  // [depth] then depth x (spine u16 LE, page u16 LE)
  uint8_t data[1 + MAX_FOOTNOTE_DEPTH * 4];
  size_t size = 0;
  data[size++] = static_cast<uint8_t>(footnoteDepth);
  for (int i = 0; i < footnoteDepth; i++) {
    const SavedPosition& pos = savedPositions[i];
    data[size++] = pos.spineIndex & 0xFF;
    data[size++] = (pos.spineIndex >> 8) & 0xFF;
    data[size++] = pos.pageNumber & 0xFF;
    data[size++] = (pos.pageNumber >> 8) & 0xFF;
  }
  HalFile f;
  if (!Storage.openFileForWrite("ERS", epub->getCachePath() + "/links.bin", f)) return;
  if (f.write(data, size) != size) LOG_ERR("ERS", "Failed to write link stack");
}

void EpubReaderActivity::loadLinkStack() {
  const std::string path = epub->getCachePath() + "/links.bin";
  if (!Storage.exists(path.c_str())) return;
  {
    HalFile f;
    uint8_t data[1 + MAX_FOOTNOTE_DEPTH * 4];
    if (Storage.openFileForRead("ERS", path, f)) {
      const int size = f.read(data, sizeof(data));
      const int depth = size > 0 ? data[0] : 0;
      if (depth >= 1 && depth <= MAX_FOOTNOTE_DEPTH && size == 1 + depth * 4) {
        const int spineCount = epub->getSpineItemsCount();
        bool valid = true;
        for (int i = 0; i < depth; i++) {
          const uint8_t* p = data + 1 + i * 4;
          savedPositions[i] = {p[0] | (p[1] << 8), p[2] | (p[3] << 8)};
          valid = valid && savedPositions[i].spineIndex < spineCount;
        }
        if (valid) {
          footnoteDepth = depth;
          LOG_DBG("ERS", "Loaded link stack, depth %d", depth);
        }
      }
    }
  }
  // Consumed once: a later exit rewrites it, and an unclean shutdown must not
  // resurrect a stale stack.
  Storage.remove(path.c_str());
}

void EpubReaderActivity::restoreSavedPosition() {
  if (footnoteDepth <= 0) return;
  footnoteDepth--;
  const auto& pos = savedPositions[footnoteDepth];
  LOG_DBG("ERS", "Restoring position [%d]: spine %d, page %d", footnoteDepth, pos.spineIndex, pos.pageNumber);

  {
    RenderLock lock;
    clearDeferredReposition();
    currentSpineIndex = pos.spineIndex;
    nextPageNumber = pos.pageNumber;
    section.reset();
  }
  requestUpdate();
}

void EpubReaderActivity::loadCachedBookmarks() {
  if (!epub) {
    cachedBookmarks.clear();
    cachedBookmarksReadable = false;
    currentPageBookmarked = false;
    return;
  }

  cachedBookmarksReadable =
      BookmarkFile::load(epub->getPath(), cachedBookmarks) != BookmarkFile::LoadResult::Unavailable;
  updateBookmarkFlag();
}

void EpubReaderActivity::addBookmark() {
  RenderLock lock(*this);
  addBookmark(lock);
}

void EpubReaderActivity::addBookmark(const RenderLock&) {
  if (!section || !epub) return;
  if (!cachedBookmarksReadable) {
    loadCachedBookmarks();
    if (!cachedBookmarksReadable) {
      bookmarkMessage = StrId::STR_SAVED_ITEMS_ERROR;
      showBookmarkMessage = true;
      bookmarkMessageTime = millis();
      requestUpdate();
      return;
    }
  }
  LOG_DBG("ERS", "Toggle bookmark at spine %d, page %d", currentSpineIndex, section ? section->currentPage : -1);
  const int currentPage = section->currentPage;
  const int pageCount = section->estimatedTotalPages();

  SavedProgressPosition progress = ProgressMapper::toSavedProgress(epub, getCurrentPosition());
  const ProgressRange pageRange = getPageProgressRange(epub, currentSpineIndex, currentPage, pageCount);

  const auto matches = [&](const BookmarkEntry& bookmark) {
    return bookmarkMatchesProgress(bookmark, currentSpineIndex, currentPage, pageCount, pageRange);
  };
  bool saved;
  if (std::any_of(cachedBookmarks.begin(), cachedBookmarks.end(), matches)) {
    // Serialize the kept rows before changing the cache.
    const BookmarkFile::Omit omit{[](const BookmarkEntry& bookmark, const void* context) {
                                    return (*static_cast<const decltype(matches)*>(context))(bookmark);
                                  },
                                  &matches};
    saved = BookmarkFile::save(epub->getPath(), cachedBookmarks, omit);
    if (saved) {
      cachedBookmarks.erase(std::remove_if(cachedBookmarks.begin(), cachedBookmarks.end(), matches),
                            cachedBookmarks.end());
      bookmarkMessage = StrId::STR_BOOKMARK_REMOVED;
    }
  } else {
    std::string pageText;
    if (currentPage >= 0 && currentPage < pageCount) {
      pageText = section->getTextFromSectionFile();
    }
    BookmarkEntry entry;
    entry.percentage = progress.percentage;
    entry.xpath = progress.xpath;
    entry.summary = BookmarkUtil::sanitizeBookmarkSummary(pageText);
    entry.computedSpineIndex = currentSpineIndex;
    entry.computedChapterPageCount = pageCount;
    entry.computedChapterProgress = currentPage;
    const std::optional<uint32_t> offset =
        currentPageVisibleOffset.has_value() ? currentPageVisibleOffset
        : (currentPage >= 0 && currentPage < section->pageCount)
            ? section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage))
            : std::nullopt;
    if (offset.has_value()) {
      entry.visibleTextOffset = *offset;
      entry.hasVisibleTextOffset = true;
    }
    cachedBookmarks.insert(cachedBookmarks.begin(), std::move(entry));
    saved = BookmarkFile::save(epub->getPath(), cachedBookmarks);
    if (saved) {
      bookmarkMessage = StrId::STR_BOOKMARK_ADDED;
    } else {
      cachedBookmarks.erase(cachedBookmarks.begin());
    }
  }

  if (saved) {
    updateBookmarkFlag();
  } else {
    LOG_ERR("ERS", "Failed to save bookmarks");
    loadCachedBookmarks();
    bookmarkMessage = StrId::STR_BOOKMARK_SAVE_INCOMPLETE;
    showBookmarkMessage = true;
    bookmarkMessageTime = millis();
  }
  requestUpdate();
}

void EpubReaderActivity::updateBookmarkFlag() {
  if (!section || !epub || cachedBookmarks.empty()) {
    currentPageBookmarked = false;
    return;
  }
  const int pageCount = section->estimatedTotalPages();
  const ProgressRange pageRange = getPageProgressRange(epub, currentSpineIndex, section->currentPage, pageCount);
  currentPageBookmarked = std::any_of(cachedBookmarks.begin(), cachedBookmarks.end(), [&](const BookmarkEntry& b) {
    return bookmarkMatchesProgress(b, currentSpineIndex, section->currentPage, pageCount, pageRange);
  });
}

ScreenshotInfo EpubReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  info.readerType = ScreenshotInfo::ReaderType::Epub;
  if (epub) {
    snprintf(info.title, sizeof(info.title), "%s", epub->getTitle().c_str());
    info.spineIndex = currentSpineIndex;
  }
  // With the section released (reader left from the chapter list), the saved position stands in.
  const ChapterPosition position = chapterPosition();
  if (section || position.hasTotal()) {
    info.currentPage = position.displayPage();
    info.totalPages = position.totalPages;
    if (epub && epub->getBookSize() > 0 && position.hasTotal()) {
      // Plugins and persisted session statistics use the original byte-weighted percentage.
      const float fraction = epub->calculateProgress(currentSpineIndex, position.chapterFraction());
      info.progressPercent =
          std::isfinite(fraction) ? static_cast<int>(std::clamp(fraction, 0.0f, 1.0f) * 100 + 0.5f) : 0;
      // 100 only on the last page of a fully laid-out chapter: rounding must not
      // report a long book finished early. Without the section that is unknown.
      const bool lastPage = section && currentSpineIndex == epub->getSpineItemsCount() - 1 && !section->isBuilding() &&
                            !section->isPartial() && position.displayPage() >= position.totalPages;
      const float chapterEnd = static_cast<float>(position.displayPage()) / static_cast<float>(position.totalPages);
      const int endPct = static_cast<int>(epub->calculateProgress(currentSpineIndex, chapterEnd) * 100.0f);
      info.endProgressPercent = lastPage ? 100 : std::clamp(endPct, 0, 99);
    }
  }
  if (isAtEndOfBook()) info.endProgressPercent = 100;
  return info;
}

int EpubReaderActivity::getProgressBasisPoints() const {
  if (isAtEndOfBook()) return 10000;
  if (!epub || !section || epub->getBookSize() == 0) return getProgressPercent() * 100;
  const int totalPages = section->estimatedTotalPages();
  if (totalPages <= 0) return getProgressPercent() * 100;
  const float chapterProgress = static_cast<float>(section->currentPage) / static_cast<float>(totalPages);
  const int basisPoints =
      static_cast<int>(epub->calculateProgress(currentSpineIndex, chapterProgress) * 10000.0f + 0.5f);
  return std::clamp(basisPoints, 0, 10000);
}

CrossPointPosition EpubReaderActivity::getCurrentPosition() const {
  const int currentPage = section ? section->currentPage : nextPageNumber;
  const int totalPages = section ? section->estimatedTotalPages() : cachedChapterTotalPageCount;
  std::optional<uint16_t> paragraphIndex;
  if (section && currentPage >= 0 && currentPage < section->pageCount) {
    const uint16_t paragraphPage =
        currentPage > 0 ? static_cast<uint16_t>(currentPage - 1) : static_cast<uint16_t>(currentPage);
    if (const auto pIdx = section->getParagraphIndexForPage(paragraphPage)) {
      paragraphIndex = *pIdx;
    }
  }

  CrossPointPosition localPos = {currentSpineIndex, currentPage, totalPages};
  localPos.hasResolvedSpineIndex = true;
  localPos.hasMappedPage = true;
  if (section && currentPage >= 0 && currentPage < section->pageCount) {
    if (const auto offset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage))) {
      localPos.visibleTextOffset = *offset;
      localPos.hasVisibleTextOffset = true;
    }
  }
  if (paragraphIndex.has_value()) {
    localPos.paragraphIndex = *paragraphIndex;
    localPos.hasParagraphIndex = true;
  }
  return localPos;
}
