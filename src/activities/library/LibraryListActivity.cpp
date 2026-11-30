#include "LibraryListActivity.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <Epub.h>
#include <FreeInkUIIcon.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <cstdio>
#include <optional>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/reader/BookCompletion.h"
#include "activities/reader/ReadingStatsStore.h"
#include "activities/settings/EnumSelectionActivity.h"
#include "activities/settings/ReadingStatsActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/LibraryCoverGrid.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/icons/headerIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/search32.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"
#include "util/BookMove.h"
#include "util/BookProgress.h"

namespace fui = freeink::ui;

namespace {
constexpr int SIDE_PADDING = 12;
constexpr size_t RECENT_SEARCH_TEXT_BYTES = 512;

// Side clearance for the footer text in the panel's bottom corners.
int bottomCornerClearance() {
  const auto& board = BoardConfig::ACTIVE;
  return board.bottomCornerRadius != 0 ? board.bottomCornerRadius : board.cornerRadius;
}

constexpr unsigned long LONG_PRESS_MS = 1000;

constexpr int RECENT_TAB = static_cast<int>(libraryview::Tab::Recent);
constexpr int TITLE_TAB = static_cast<int>(libraryview::Tab::Title);
constexpr int AUTHOR_TAB = static_cast<int>(libraryview::Tab::Author);
constexpr int SERIES_TAB = static_cast<int>(libraryview::Tab::Series);
constexpr int GENRE_TAB = static_cast<int>(libraryview::Tab::Genre);
constexpr int OPENED_VIEW = static_cast<int>(libraryview::Tab::RecentlyOpened);
constexpr int ADDED_VIEW = static_cast<int>(libraryview::Tab::DateAdded);
constexpr int TAB_SLOTS = GENRE_TAB + 1;
static_assert(TAB_SLOTS == libraryview::MAIN_TAB_COUNT);

constexpr bool isDescending(const library::SortOrder order) {
  return order == library::SortOrder::RecentDesc || order == library::SortOrder::TitleDesc ||
         order == library::SortOrder::AuthorDesc || order == library::SortOrder::SeriesDesc ||
         order == library::SortOrder::GenreDesc || order == library::SortOrder::AuthorFirstDesc ||
         order == library::SortOrder::DateAddedDesc;
}

constexpr bool isRecentSort(const library::SortOrder order) {
  return order == library::SortOrder::RecentAsc || order == library::SortOrder::RecentDesc;
}

constexpr bool isFlatSort(const library::SortOrder order) {
  return order == library::SortOrder::RecentAsc || order == library::SortOrder::RecentDesc ||
         order == library::SortOrder::DateAddedAsc || order == library::SortOrder::DateAddedDesc;
}

constexpr bool isAuthorSort(const library::SortOrder order) {
  return order == library::SortOrder::AuthorAsc || order == library::SortOrder::AuthorDesc ||
         order == library::SortOrder::AuthorFirstAsc || order == library::SortOrder::AuthorFirstDesc;
}

constexpr bool isSeriesSort(const library::SortOrder order) {
  return order == library::SortOrder::SeriesAsc || order == library::SortOrder::SeriesDesc;
}

constexpr bool isMetadataSort(const library::SortOrder order) {
  return isSeriesSort(order) || order == library::SortOrder::GenreAsc || order == library::SortOrder::GenreDesc;
}

constexpr library::SortOrder orderForTab(const int tab, const uint8_t descendingTabs) {
  constexpr library::SortOrder orders[][2] = {{library::SortOrder::RecentAsc, library::SortOrder::RecentDesc},
                                              {library::SortOrder::TitleAsc, library::SortOrder::TitleDesc},
                                              {library::SortOrder::AuthorAsc, library::SortOrder::AuthorDesc},
                                              {library::SortOrder::SeriesAsc, library::SortOrder::SeriesDesc},
                                              {library::SortOrder::GenreAsc, library::SortOrder::GenreDesc},
                                              {library::SortOrder::AuthorFirstAsc, library::SortOrder::AuthorFirstDesc},
                                              {library::SortOrder::RecentAsc, library::SortOrder::RecentDesc},
                                              {library::SortOrder::DateAddedAsc, library::SortOrder::DateAddedDesc}};
  static_assert(sizeof(orders) / sizeof(orders[0]) == libraryview::TAB_COUNT);
  return orders[tab][(descendingTabs & (1u << tab)) != 0];
}

const char* tabLabelFor(const int tab) {
  static constexpr StrId labels[] = {StrId::STR_LIBRARY_TAB_RECENT, StrId::STR_LIBRARY_TAB_TITLE,
                                     StrId::STR_LIBRARY_TAB_AUTHOR, StrId::STR_LIBRARY_TAB_SERIES,
                                     StrId::STR_LIBRARY_TAB_GENRE};
  if (tab < 0 || tab >= TAB_SLOTS) return tr(STR_LIBRARY_TAB_RECENT);
  return I18N.get(labels[tab]);
}

}  // namespace

LibraryListActivity::LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiTabListActivity("Library", renderer, mappedInput, true) {
  // Sort tabs share the base activity's viewport and input ownership.
}

LibraryListActivity::~LibraryListActivity() = default;

void LibraryListActivity::onEnter() {
  // One lock across the base lifecycle AND the data phase: the base onEnter
  // schedules a paint, and the render task must not read the index or the
  // filter before they are in place. The rebuild also needs the lock: the
  // render task's SD-loaded fonts read glyph data at draw time, and the walk
  // needs the card to itself.
  RenderLock lock(*this);
  loadViewPreferences();
  rowFileScratch.reserve(512);
  seriesScratch.reserve(128);
  genreScratch.reserve(128);
  metadataKeyScratch.reserve(512);
  previousGroupScratch.reserve(512);
  if ((SETTINGS.recentBooksView == CrossPointSettings::RECENT_BOOKS_GRID || SETTINGS.libraryTitleCoverGrid) &&
      UITheme::supportsCoverGrid()) {
    recentGrid = makeUniqueNoThrow<LibraryCoverGrid>(renderer);
    if (!recentGrid) LOG_ERR("LIB", "OOM: library cover grid; using list");
  }
  UiTabListActivity::onEnter();
  app.on(ACTION_SEARCH, &LibraryListActivity::searchActionTrampoline, this);
  app.on(ACTION_REBUILD, &LibraryListActivity::rebuildActionTrampoline, this);
  app.on(ACTION_BACK, &LibraryListActivity::backActionTrampoline, this);
  app.on(ACTION_SORT, &LibraryListActivity::sortActionTrampoline, this);

  // Recent is backed by the resident store. Prune before opening the index so
  // its persistence write never overlaps the long-lived index reader.
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();

  refreshViewIndex();
  applyFilter();
  if (!historyView()) resolvePinned();

  // Entered while Confirm was still held (typical when launched from the home
  // menu): ignore its release, or we would open whatever sits at row 0.
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

bool LibraryListActivity::historyView() const { return activeTabIndex == OPENED_VIEW; }

void LibraryListActivity::refreshViewIndex() {
  const bool readMetadata = SETTINGS.libraryUseMetadata != 0;
  const bool rebuildNeeded = library::isLibraryIndexDirty() || index.ioFailed() ||
                             (!index.isOpen() && !index.open(library::libraryIndexPath())) ||
                             index.header().metadataEnabled != readMetadata;
  if (rebuildNeeded) {
    index.close();
    // Reading history remains usable without a derived index or a card scan.
    if (!historyView()) {
      GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
      rebuildIndex();
      if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
    }
  }
  degraded = !historyView() && index.isOpen() && index.ranksDegraded();
  if (index.isOpen() && index.dedupDegraded()) {
    LOG_ERR("LIB", "index was built without duplicate detection");
  }
}

void LibraryListActivity::onExit() {
  index.close();
  recentGrid.reset();
  for (std::string* scratch :
       {&rowFileScratch, &seriesScratch, &genreScratch, &metadataKeyScratch, &previousGroupScratch}) {
    std::string().swap(*scratch);
  }
  Activity::onExit();
}

bool LibraryListActivity::rebuildIndex() {
  library::BuildStats stats;
  const bool ok = library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0);
  if (!ok) {
    LOG_ERR("LIB", "index build failed");
    return false;
  }
  LOG_INF("LIB", "reconciled: %u unchanged, %u added, %u renamed, %u removed, %u enriched (%u dup, %u unreadable)",
          static_cast<unsigned>(stats.unchanged), static_cast<unsigned>(stats.added),
          static_cast<unsigned>(stats.renamed), static_cast<unsigned>(stats.removed),
          static_cast<unsigned>(stats.enriched), static_cast<unsigned>(stats.duplicatesDropped),
          static_cast<unsigned>(stats.unreadableSkipped));
  if (stats.dedupDegraded) LOG_ERR("LIB", "rebuild completed without duplicate detection");
  return true;
}

void LibraryListActivity::swallowHeldReleases() {
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
}

int LibraryListActivity::selectedEntry() const {
  const int entry = ringPos() - 1;
  return entry < 0 ? 0 : entry;
}

// Leading store rows are either the whole history view or the Recent overlay.
int LibraryListActivity::pinnedCount() const {
  if (historyView()) return filterFailed ? 0 : pinnedTotal;
  if (activeTabIndex != RECENT_TAB || !query.empty() || filterFailed || !isDescending(sortOrder)) return 0;
  return pinnedTotal;
}

void LibraryListActivity::resolvePinned() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinnedTotal = 0;
  const size_t count = std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS);
  const std::string needle = historyView() ? library::fold(query) : std::string();
  if (historyView()) filterFailed = false;
  for (size_t i = 0; i < count; ++i) {
    const auto& path = books[i].path;
    if (!matchesFormat(path)) continue;
    if (!needle.empty()) {
      std::string_view title, author;
      if (!recentTextViews(i, title, author)) continue;
      if (title.size() >= RECENT_SEARCH_TEXT_BYTES || author.size() >= RECENT_SEARCH_TEXT_BYTES - title.size()) {
        filterFailed = true;
        pinnedTotal = 0;
        return;
      }
      metadataKeyScratch.assign(title);
      metadataKeyScratch.push_back(' ');
      metadataKeyScratch.append(author);
      library::foldInto(metadataKeyScratch, seriesScratch);
      if (!library::matchesQuery(seriesScratch, needle)) continue;
    }
    if (SETTINGS.libraryHideFinishedBooks && readingstats::bookCompletion(path).value_or(false)) continue;
    pinnedStoreIndices[pinnedTotal] = static_cast<uint8_t>(i);
    pinnedAscRows[pinnedTotal++] = 0xFFFF;
  }
  if (historyView() && !isDescending(sortOrder)) std::reverse(pinnedStoreIndices, pinnedStoreIndices + pinnedTotal);
  if (pinnedTotal > 0 && index.isOpen()) {
    constexpr int batchSize = 8;
    library::BookIdentity identities[batchSize];
    bool matched = true;
    for (int start = 0; start < pinnedTotal; start += batchSize) {
      const int batch = std::min<int>(batchSize, pinnedTotal - start);
      for (int i = 0; i < batch; i++) {
        const std::string& path = books[pinnedStoreIndices[start + i]].path;
        identities[i].pathHash = library::clixPathHash(path.data(), path.size());
        // Size only prefilters; failed stats fall back to the complete path hash.
        identities[i].fileSize = 0;
        HalFile file;
        if (Storage.openFileForRead("LIB", path.c_str(), file))
          identities[i].fileSize = static_cast<uint32_t>(file.fileSize());
      }
      if (!index.recentRowsFor(identities, batch, pinnedAscRows + start)) {
        matched = false;
        break;
      }
    }
    if (!matched) {
      if (historyView()) {
        std::fill(pinnedAscRows, pinnedAscRows + pinnedTotal, 0xFFFF);
        index.close();
        LOG_ERR("LIB", "recent metadata lookup failed; history retained");
      } else {
        // Without the match the overlay would duplicate every pinned book that is
        // also in the index; better to drop the pins than to show doubles.
        LOG_ERR("LIB", "recent-book lookup failed; overlay disabled");
        pinnedTotal = 0;
      }
    }
  }
  refreshOverlap();
}

void LibraryListActivity::refreshOverlap() {
  overlapCount = 0;
  if (historyView()) return;
  const int total = static_cast<int>(index.bookCount());
  for (int i = 0; i < pinnedTotal; i++) {
    if (pinnedAscRows[i] == 0xFFFF || pinnedAscRows[i] >= total) continue;
    const uint16_t row =
        isDescending(sortOrder) ? static_cast<uint16_t>(total - 1 - pinnedAscRows[i]) : pinnedAscRows[i];
    if (filtersActive()) {
      if (!filtered) continue;
      const auto end = filtered.get() + filteredCount;
      const auto found = std::lower_bound(filtered.get(), end, row);
      if (found == end || *found != row) continue;
      overlapRows[overlapCount++] = static_cast<uint16_t>(found - filtered.get());
    } else {
      overlapRows[overlapCount++] = row;
    }
  }
  std::sort(overlapRows, overlapRows + overlapCount);
}

void LibraryListActivity::openSelectedBook() {
  RenderLock lock(*this);
  std::string path;
  if (!rowPathFor(selectedEntry(), path)) return;
  lock.unlock();
  openBookByPath(path);
}

bool LibraryListActivity::rowPathFor(const int entry, std::string& path) {
  path.clear();
  if (entry < 0 || entry >= bookRowCount()) return false;
  if (entry < pinnedCount()) {
    const auto& books = RECENT_BOOKS.getBooks();
    const auto stored = pinnedStoreIndices[entry];
    if (stored >= books.size()) return false;
    path = books[stored].path;
  } else {
    if (!index.isOpen()) return false;
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    if (ordinal == 0xFFFF) return false;

    library::ClixRecord record{};
    if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
      LOG_ERR("LIB", "cannot resolve path for row %d", entry);
      return false;
    }
  }
  return true;
}

// Shared by row activation and the options menu: the reader screen this opens
// has its own surfaces; a lingering tap flash would gray an unrelated element
// there. Release the index before the reader takes ownership of its files.
void LibraryListActivity::openBookByPath(const std::string& path) {
  {
    RenderLock lock(*this);
    app.clearTapFlash();
    index.close();
  }
  onSelectBook(path);
}

void LibraryListActivity::activateIndex(const int index) {
  if (groupsCollapsed) {
    RenderLock lock(*this);
    expandGroup(index);
  } else {
    openSelectedBook();
  }
}

// Book options are available on every shelf. Collapsed groups remain direct
// selections; a held group expands it just like a normal selection.
void LibraryListActivity::onRowLongPress(const int index) {
  if (index < 0 || index >= listCount()) return;
  if (groupsCollapsed) {
    activateIndex(index);
  } else if (isRecentSort(sortOrder)) {
    showRecentBookOptions(index);
  } else {
    showShelfBookOptions(index);
  }
}

void LibraryListActivity::showShelfBookOptions(const int entry) {
  RenderLock lock(*this);
  if (groupsCollapsed || entry < 0 || entry >= listCount()) return;
  std::string path, title, author;
  if (!rowPathFor(entry, path) || !rowTextFor(entry, title, author)) {
    LOG_ERR("LIB", "cannot resolve shelf row %d", entry);
    return;
  }
  const bool canGroup = query.empty() && groupable();
  const char* GROUP_OPTIONS[] = {tr(STR_OPEN), tr(STR_LIBRARY_BROWSE_GROUPS), tr(STR_READING_STATISTICS),
                                 tr(STR_DELETE)};
  const char* FLAT_OPTIONS[] = {tr(STR_OPEN), tr(STR_READING_STATISTICS), tr(STR_DELETE)};
  app.clearTapFlash();
  optionPopup.show(tr(STR_LIBRARY), title.c_str(), canGroup ? GROUP_OPTIONS : FLAT_OPTIONS, canGroup ? 4 : 3, 0,
                   [this, path, title, entry, canGroup](const int choice) {
                     swallowHeldReleases();
                     if (choice == 0) {
                       openBookByPath(path);
                     } else if (canGroup && choice == 1) {
                       RenderLock lock(*this);
                       collapseGroups(entry);
                     } else if (choice == (canGroup ? 2 : 1)) {
                       openBookStatistics(path, title);
                     } else if (choice == (canGroup ? 3 : 2)) {
                       promptDeleteBookByPath(path, title);
                     }
                   });
  requestUpdate();
}

// Recent-shelf long-press menu (button hold and touch long-press). The first
// rows may come from RecentBooksStore; the rest are index rows sorted by
// modification time. Only store rows can be removed from recents.
void LibraryListActivity::showRecentBookOptions(const int entry) {
  RenderLock lock(*this);
  if (entry < 0 || entry >= listCount()) return;

  std::string path;
  std::string title;
  const bool isStoreRow = entry < pinnedCount();
  if (isStoreRow) {
    const auto& books = RECENT_BOOKS.getBooks();
    const auto stored = pinnedStoreIndices[entry];
    if (stored >= books.size()) return;
    path = books[stored].path;
    title = books[stored].title;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    library::ClixRecord record{};
    std::string author;
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path) ||
        !rowTextFor(entry, title, author)) {
      LOG_ERR("LIB", "cannot resolve Recent row %d", entry);
      return;
    }
  }

  const char* STORE_OPTIONS[] = {tr(STR_OPEN), tr(STR_REMOVE_FROM_RECENTS), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD),
                                 tr(STR_READING_STATISTICS)};
  const char* INDEX_OPTIONS[] = {tr(STR_OPEN), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD), tr(STR_READING_STATISTICS)};
  app.clearTapFlash();
  optionPopup.show(tr(STR_LIBRARY), title.c_str(), isStoreRow ? STORE_OPTIONS : INDEX_OPTIONS, isStoreRow ? 5 : 4, 0,
                   [this, path, title, isStoreRow](const int choice) {
                     swallowHeldReleases();
                     switch (choice) {
                       case 0:
                         openBookByPath(path);
                         break;
                       case 1:
                         if (isStoreRow) {
                           promptRemoveRecentBook(path, title);
                         } else {
                           promptDeleteBookByPath(path, title);
                         }
                         break;
                       case 2:
                         if (isStoreRow)
                           promptDeleteBookByPath(path, title);
                         else
                           promptRebuildIndex();
                         break;
                       case 3:
                         if (isStoreRow)
                           promptRebuildIndex();
                         else
                           openBookStatistics(path, title);
                         break;
                       case 4:
                         if (isStoreRow) openBookStatistics(path, title);
                         break;
                       default:
                         break;
                     }
                   });
  requestUpdate();
}

void LibraryListActivity::openBookStatistics(const std::string& path, const std::string& title) {
  RenderLock lock(*this);
  const bool reopenIndex = index.isOpen();
  index.close();
  const bool hideFinished = reopenIndex && !historyView() && SETTINGS.libraryHideFinishedBooks;
  const bool wasFinished = hideFinished && readingstats::bookCompletion(path).value_or(false);
  const int recentCount = RECENT_BOOKS.getCount();
  auto screen = ReadingStatsActivity::forClosedBook(renderer, mappedInput, path, title);
  if (!screen) {
    LOG_ERR("LIB", "Cannot open book statistics screen");
    restoreIndexAfterStatistics(reopenIndex);
    statisticsOpenFailed = true;
    requestUpdate();
    return;
  }
  lock.unlock();
  startActivityForResult(
      std::move(screen), [this, reopenIndex, path, hideFinished, wasFinished, recentCount](const ActivityResult&) {
        swallowHeldReleases();
        RenderLock lock(*this);
        const bool refreshRows = recentCount != RECENT_BOOKS.getCount() ||
                                 (hideFinished && wasFinished != readingstats::bookCompletion(path).value_or(false));
        restoreIndexAfterStatistics(reopenIndex, refreshRows);
        requestUpdate();
      });
}

void LibraryListActivity::restoreIndexAfterStatistics(bool reopenIndex, bool refreshRows) {
  if (historyView()) {
    refreshViewIndex();
    resetAfterRebuild();
    return;
  }
#if defined(CROSSPOINT_EXPERIMENTAL_COMPLETION_MOVE)
  if (reopenIndex && library::isLibraryIndexDirty()) {
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    if (rebuildIndex() && index.open(library::libraryIndexPath())) {
      degraded = index.ranksDegraded();
      resetAfterRebuild();
      return;
    }
    LOG_ERR("LIB", "cannot rebuild library index after statistics");
    filterFailed = true;
    filteredCount = 0;
    pinnedTotal = 0;
    closeRouting();
    return;
  }
#endif
  if (!reopenIndex) return;
  if (index.open(library::libraryIndexPath())) {
    if (refreshRows) {
      closeRouting();
      resetAfterRebuild();
    }
    return;
  }
  LOG_ERR("LIB", "cannot reopen library index after statistics");
  filterFailed = true;
  filteredCount = 0;
  pinnedTotal = 0;
  closeRouting();
}

#if FREEINK_CAP_TOUCH
void LibraryListActivity::swipeDelete(const int entry) {
  activeNav().selected = entry + 1;
  if (isRecentSort(sortOrder) && entry < pinnedCount()) {
    const auto& book = RECENT_BOOKS.getBooks()[pinnedStoreIndices[entry]];
    promptDeleteBookByPath(book.path, book.title);
  } else {
    promptDeleteBook(entry);
  }
}
#endif

// Manual index refresh, same card discipline as the onEnter rebuild: the walk
// wants the card to itself, and the render task must not read the index (or
// the filter) around it.
void LibraryListActivity::promptRebuildIndex() {
  RenderLock lock(*this);
  GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
  index.close();
  rebuildIndex();
  if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
  resetAfterRebuild();
  requestUpdate(true);
}

void LibraryListActivity::resetAfterRebuild() {
  // Sort positions, group starts, and pinned rows all point into the old order.
  applyFilter();
  if (!historyView()) resolvePinned();
  auto& nav = activeNav();
  const int count = listCount();
  if (count == 0) {
    nav.selected = 0;
  } else if (nav.selected > count) {
    nav.selected = count;
  }
  nav.followOnBuild = true;
}

void LibraryListActivity::promptRemoveRecentBook(const std::string& path, const std::string& title) {
  RenderLock lock(*this);
  const bool reopenIndex = index.isOpen();
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: recent removal confirmation");
    if (reopenIndex && !index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  lock.unlock();
  startActivityForResult(std::move(confirmation), [this, path, reopenIndex](const ActivityResult& result) {
    swallowHeldReleases();
    RenderLock lock(*this);
    if (reopenIndex && !index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {
      resolvePinned();
      closeRouting();
      auto& nav = activeNav();
      const int count = listCount();
      if (count == 0) {
        nav.selected = 0;
      } else if (nav.selected > count) {
        nav.selected = count;
      }
      nav.followOnBuild = true;
    }
  });
}

void LibraryListActivity::promptDeleteBook(const int entry) {
  RenderLock lock(*this);
  if (!index.isOpen() || entry < 0 || entry >= bookRowCount()) return;
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  if (ordinal == 0xFFFF) return;

  std::string path;
  library::ClixRecord record{};
  if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
    LOG_ERR("LIB", "cannot resolve path for row %d", entry);
    return;
  }
  std::string title;
  std::string author;
  rowTextFor(entry, title, author);
  lock.unlock();
  promptDeleteBookByPath(path, title);
}

void LibraryListActivity::promptDeleteBookByPath(const std::string& path, const std::string& title) {
  RenderLock lock(*this);
  // The dialog and the delete both want the card; reopen when we resume.
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: delete confirmation");
    if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  lock.unlock();
  startActivityForResult(std::move(confirmation), [this, path](const ActivityResult& result) {
    swallowHeldReleases();
    const bool accepted = !result.isCancelled && !bookmove::pending();
    // The journal owner acquires the render lock before taking the storage lock.
    auto issue = BookDeleteIssue::None;
    const bool removed = accepted && removeBookFileWithReceipt(path, &issue);
    {
      // Same lock rationale as onEnter: the walk wants the card to itself, and
      // the render task must not read the index (or the filter) around the
      // rebuild.
      RenderLock lock(*this);
      if (removed) {
        if (RECENT_BOOKS.removeByPath(path)) RECENT_BOOKS.saveToFile();
        GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
        rebuildIndex();
      } else if (accepted) {
        LOG_ERR("LIB", "cannot delete %s", path.c_str());
      }
      if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
      if (removed) {
        resetAfterRebuild();
      }
    }
    if (accepted) {
      closeRouting();
      if (const char* message = bookDeleteIssueMessage(issue)) {
        RenderLock lock(*this);
        const char* options[] = {tr(STR_OK_BUTTON)};
        optionPopup.showMessage(tr(STR_DELETE), message, options, 1, 0, [](int) {});
      }
      requestUpdate(true);
    }
  });
}

void LibraryListActivity::openSearch() {
  app.clearTapFlash();
  // No key filtering here on purpose. Greying out the letters that lead nowhere
  // was built, tested on device and removed: a letter you can see but cannot
  // reach reads as a broken keyboard, and the eye keeps returning to it.
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,
                                                           InputType::Text);
  if (!keyboard) {
    LOG_ERR("LIB", "OOM: search keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    RenderLock lock(*this);
    query = std::get<KeyboardResult>(result.data).text;
    applyFilter();
    refreshOverlap();
    auto& nav = activeNav();
    if (!query.empty() && bookRowCount() == 0 && !degraded) {
      // Up from the tab bar reopens Search even with no results.
      nav.selected = 0;
    } else {
      // A non-empty result belongs to the list: land on
      // its first surviving row, not on the strip.
      nav.selected = 1;
    }
    nav.top = 0;
    requestUpdate();
  });
}

void LibraryListActivity::stepTab(const int direction) {
  const int next = (activeTab() + (direction > 0 ? 1 : TAB_SLOTS - 1)) % TAB_SLOTS;
  selectTab(next, false);
}

void LibraryListActivity::onTabAction(const int index) {
  app.clearTapFlash();
  selectTab(index, true);
}

void LibraryListActivity::selectTab(const int index, const bool toggleIfActive) {
  if (index < 0 || index >= TAB_SLOTS) return;
  selectView(index == activeTab() ? activeTabIndex : index, toggleIfActive);
}

void LibraryListActivity::selectView(const int index, const bool toggleIfActive) {
  RenderLock lock(*this);
#if FREEINK_CAP_TOUCH
  closeSwipeDelete();
#endif
  if (index < 0 || index >= libraryview::TAB_COUNT) return;
  const bool wasHistory = historyView();
  if (toggleIfActive && index == activeTabIndex) descendingTabs ^= static_cast<uint8_t>(1u << index);
  sortOrder = orderForTab(index, descendingTabs);
  // The filter and the overlap rows hold positions in the old order, so they
  // must be rebuilt.
  activeTabIndex = index;
  refreshViewIndex();
  applyFilter();
  if (wasHistory && !historyView())
    resolvePinned();
  else
    refreshOverlap();
  // Return focus to the tabs after either a tab tap or a picker selection.
  auto& nav = activeNav();
  nav.selected = 0;
  nav.top = 0;
  requestUpdate();
  auto& saved = SETTINGS.libraryView;
  if (saved.tab != activeTabIndex || saved.descendingTabs != descendingTabs) {
    saved.tab = static_cast<uint8_t>(activeTabIndex);
    saved.descendingTabs = descendingTabs;
    if (!SETTINGS.saveToFile()) LOG_ERR("LIB", "Cannot save Library view");
  }
}

void LibraryListActivity::loadViewPreferences() {
  activeTabIndex = SETTINGS.libraryView.tab;
  descendingTabs = SETTINGS.libraryView.descendingTabs;
  sortOrder = orderForTab(activeTabIndex, descendingTabs);
}

void LibraryListActivity::toggleSortDirection() { selectView(activeTabIndex, true); }

void LibraryListActivity::openSortPicker() {
  static constexpr StrId choices[] = {StrId::STR_LIBRARY_REVERSE_ORDER,     StrId::STR_LIBRARY_RECENT_AND_NEW,
                                      StrId::STR_LIBRARY_TAB_TITLE,         StrId::STR_LIBRARY_AUTHOR_SURNAME,
                                      StrId::STR_LIBRARY_TAB_SERIES,        StrId::STR_LIBRARY_TAB_GENRE,
                                      StrId::STR_LIBRARY_AUTHOR_FIRST_NAME, StrId::STR_LIBRARY_RECENTLY_OPENED,
                                      StrId::STR_LIBRARY_DATE_ADDED,        StrId::STR_LIBRARY_REBUILD};
  static_assert(sizeof(choices) / sizeof(choices[0]) == libraryview::TAB_COUNT + 2);
  auto picker = makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_LIBRARY_SORT, choices,
                                                         activeTabIndex + 1);
  if (!picker) {
    LOG_ERR("LIB", "OOM: Library sort picker");
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(picker), [this](const ActivityResult& result) {
    swallowHeldReleases();
    const auto* selected = std::get_if<MenuResult>(&result.data);
    if (result.isCancelled || !selected) return;
    const int choice = selected->action;
    if (choice == 0) {
      toggleSortDirection();
    } else if (choice > 0 && choice <= libraryview::TAB_COUNT) {
      selectView(choice - 1, false);
    } else if (choice == libraryview::TAB_COUNT + 1) {
      promptRebuildIndex();
    }
  });
}

int LibraryListActivity::tabCount() const { return TAB_SLOTS; }

int LibraryListActivity::activeTab() const { return libraryview::mainTab(static_cast<uint8_t>(activeTabIndex)); }

const char* LibraryListActivity::tabLabel(const int index) const {
  if (index == RECENT_TAB && activeTabIndex == ADDED_VIEW) return tr(STR_LIBRARY_ADDED_TAB);
  if (index == RECENT_TAB && historyView()) return tr(STR_LIBRARY_OPENED_TAB);
  if (index == AUTHOR_TAB && activeTabIndex == static_cast<int>(libraryview::Tab::AuthorFirst))
    return tr(STR_LIBRARY_FIRST_NAME_TAB);
  return tabLabelFor(index);
}

fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {
  if (index != activeTab()) return fui::TabIndicator::None;
  return isDescending(sortOrder) ? fui::TabIndicator::Down : fui::TabIndicator::Up;
}

int LibraryListActivity::bookRowCount() const {
  if (historyView()) return pinnedCount();
  const int total = filtersActive() ? static_cast<int>(filteredCount) : static_cast<int>(index.bookCount());
  // Pinned books already in the index are skipped below the pins, not doubled;
  // pinned books the index missed still show, so the difference stays split.
  const int pinned = pinnedCount();
  return total + (pinned > 0 ? pinned - overlapCount : 0);
}

int LibraryListActivity::listCount() const { return groupsCollapsed ? static_cast<int>(groupCount) : bookRowCount(); }

// Entry position on screen to row position in the sort order. Identity while
// unfiltered and unpinned, so the shelf costs nothing when nothing is typed.
// With pins active, entries below pinnedCount() belong to the store and must
// not reach this; the rest walk past the pinned books' own sort rows.
int LibraryListActivity::rowFor(const int entry) const {
  const int pinned = pinnedCount();
  int row = entry - pinned;
  if (pinned > 0) {
    for (int i = 0; i < overlapCount; i++) {
      if (overlapRows[i] <= row) row++;
    }
  }
  if (filtersActive()) {
    if (row < 0 || row >= static_cast<int>(filteredCount) || !filtered) return 0;
    return filtered[row];
  }
  return row;
}

bool LibraryListActivity::groupable() const { return !degraded && !isFlatSort(sortOrder) && bookRowCount() > 0; }

uint32_t LibraryListActivity::titleInitialFor(const int entry) {
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) return 0;
  return library::foldedGroupInitial(std::string_view(record.fold, record.foldLen));
}

bool LibraryListActivity::buildGroupStarts() {
  const int count = bookRowCount();
  if (count <= 0) return false;
  if (groupCapacity < count) {
    auto starts = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(count));
    if (!starts) {
      LOG_ERR("LIB", "cannot allocate %u-byte group map", static_cast<unsigned>(count * sizeof(uint16_t)));
      return false;
    }
    groupStarts = std::move(starts);
    groupCapacity = static_cast<uint16_t>(count);
  }

  groupCount = 0;
  uint32_t previousInitial = 0;
  std::string previousAuthor;
  std::string title;
  std::string author;
  previousAuthor.reserve(128);
  title.reserve(128);
  author.reserve(128);
  for (int entry = 0; entry < count; entry++) {
    bool startsGroup = entry == 0;
    if (isAuthorSort(sortOrder)) {
      rowTextFor(entry, title, author);
      startsGroup = startsGroup || author != previousAuthor;
      previousAuthor = author;
    } else if (isMetadataSort(sortOrder)) {
      rowMetadataFor(entry, title, author);
      const std::string key = library::fold(isSeriesSort(sortOrder) ? title : author);
      startsGroup = startsGroup || key != previousAuthor;
      previousAuthor = key;
    } else {
      const uint32_t initial = titleInitialFor(entry);
      startsGroup = startsGroup || initial != previousInitial;
      previousInitial = initial;
    }
    if (startsGroup) groupStarts[groupCount++] = static_cast<uint16_t>(entry);
  }
  LOG_DBG("LIB", "group map: %u groups, %u bytes", static_cast<unsigned>(groupCount),
          static_cast<unsigned>(groupCapacity * sizeof(uint16_t)));
  return groupCount > 0;
}

int LibraryListActivity::groupForBook(const int bookEntry) const {
  int group = 0;
  while (group + 1 < groupCount && groupStarts[group + 1] <= bookEntry) group++;
  return group;
}

bool LibraryListActivity::collapseGroups(const int bookEntry) {
  if (!groupable() || !buildGroupStarts()) return false;
  expandedNav = activeNav();
  groupsCollapsed = true;
  auto& nav = activeNav();
  nav.reset(groupForBook(bookEntry) + 1);
  requestUpdate();
  return true;
}

void LibraryListActivity::expandGroup(const int groupEntry) {
  if (!groupsCollapsed || groupEntry < 0 || groupEntry >= groupCount) return;
  const int bookEntry = groupStarts[groupEntry];
  groupsCollapsed = false;
  activeNav() = expandedNav;
  auto& nav = activeNav();
  nav.selected = bookEntry + 1;
  nav.top = bookEntry;
  nav.followOnBuild = true;
  requestUpdate();
}

void LibraryListActivity::restoreExpandedList() {
  if (!groupsCollapsed) return;
  groupsCollapsed = false;
  activeNav() = expandedNav;
  requestUpdate();
}

bool LibraryListActivity::filtersActive() const {
  return !query.empty() || !SETTINGS.libraryShowEpub || !SETTINGS.libraryShowXtc || !SETTINGS.libraryShowTxt ||
         !SETTINGS.libraryShowMarkdown || SETTINGS.libraryHideFinishedBooks;
}

bool LibraryListActivity::matchesFormat(const std::string& path) const {
  return (SETTINGS.libraryShowEpub && FsHelpers::hasEpubExtension(path)) ||
         (SETTINGS.libraryShowXtc && FsHelpers::hasXtcExtension(path)) ||
         (SETTINGS.libraryShowTxt && FsHelpers::hasTxtExtension(path)) ||
         (SETTINGS.libraryShowMarkdown && FsHelpers::hasMarkdownExtension(path));
}

// Reuse one bounded row-position array. Storage failures never publish a partial view.
void LibraryListActivity::applyFilter() {
  groupsCollapsed = false;
  groupCount = 0;
  filtered.reset();
  filteredCount = 0;
  filterFailed = false;
  headerSearchTitle = query.empty() ? std::string() : "“" + query + "”";
  if (historyView()) {
    resolvePinned();
    return;
  }
  if (!filtersActive()) return;

  const std::string needle = library::fold(query);
  const int total = static_cast<int>(index.bookCount());
  if (total <= 0) return;

  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));
  if (!matches) {
    LOG_ERR("LIB", "cannot allocate %u-byte filter buffer", static_cast<unsigned>(total * sizeof(uint16_t)));
    filterFailed = true;
    return;
  }

  library::LibraryIndexFile::PathLookup paths;
  const bool selectFormats = !SETTINGS.libraryShowEpub || !SETTINGS.libraryShowXtc || !SETTINGS.libraryShowTxt ||
                             !SETTINGS.libraryShowMarkdown;
  uint16_t matchCount = 0;
  std::string path;
  std::string field;
  std::string foldedField;
  std::string remaining;
  const auto matchesSearch = [&](const library::ClixRecord& record) -> std::optional<bool> {
    remaining = needle;
    if (library::matchQueryField(std::string_view(record.fold, record.foldLen), remaining)) return true;
    const auto matchField = [&]() {
      library::foldInto(field, foldedField);
      return library::matchQueryField(foldedField, remaining);
    };
    field.clear();
    if (!index.readAuthor(record, field) && index.ioFailed()) return std::nullopt;
    if (matchField()) return true;
    if (!index.readSeries(record, field)) return std::nullopt;
    if (matchField()) return true;
    if (!index.readGenre(record, field)) return std::nullopt;
    return matchField();
  };
  for (int row = 0; row < total; row++) {
    if ((row & 31) == 0) delay(1);
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));
    library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) {
      filterFailed = true;
      return;
    }
    if (selectFormats) {
      if (!index.readName(record, path)) {
        filterFailed = true;
        return;
      }
      if (!matchesFormat(path)) continue;
    }
    const auto match = matchesSearch(record);
    if (!match.has_value()) {
      filterFailed = true;
      return;
    }
    if (!*match) continue;
    if (SETTINGS.libraryHideFinishedBooks) {
      if (!paths) paths = index.preparePathLookup();
      if (!paths || !index.readPath(record, path, paths)) {
        filterFailed = true;
        return;
      }
      if (readingstats::bookCompletion(path).value_or(false)) continue;
    }
    matches[matchCount++] = static_cast<uint16_t>(row);
  }
  filtered = std::move(matches);
  filteredCount = matchCount;
}

// Staged back-out, shared by the Back button and the header's back arrow:
// clear the search, expand collapsed groups, return focus to the tabs, then
// leave for home.
void LibraryListActivity::handleBackAction() {
  auto& nav = activeNav();
  if (!query.empty()) {
    RenderLock lock(*this);
    query.clear();
    applyFilter();
    refreshOverlap();
    nav.selected = 0;
    nav.top = 0;
    requestUpdate();
  } else if (groupsCollapsed) {
    restoreExpandedList();
  } else if (!tabsFocused() && !degraded) {
    // Keep the current list and viewport while returning focus to the tabs.
    nav.selected = 0;
    requestUpdate();
  } else {
    onGoHome();
  }
}

void LibraryListActivity::searchActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->openSearch();
}

void LibraryListActivity::backActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->handleBackAction();
}

void LibraryListActivity::rebuildActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->promptRebuildIndex();
}

void LibraryListActivity::sortActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->openSortPicker();
}

// Title and author for one entry, read straight from the index. Only ever
// called for rows about to be drawn, so at most a screenful of strings exists
// at once.
bool LibraryListActivity::rowTextFor(const int entry, std::string& title, std::string& author, std::string* fileName) {
  title.clear();
  author.clear();
  if (fileName) fileName->clear();
  if (entry < pinnedCount()) {
    const auto& books = RECENT_BOOKS.getBooks();
    if (entry < 0) return false;
    const auto stored = pinnedStoreIndices[entry];
    if (stored >= books.size()) return false;
    const auto& book = books[stored];
    if (historyView()) {
      if (fileName) *fileName = book.path;
      return recentTextFor(stored, title, author);
    }
    title = book.title;
    author = book.author;
    if (fileName) *fileName = book.path;
    return true;
  }
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal != 0xFFFF && index.readRecord(ordinal, record)) {
    // The build already decided both fields — from the book's own metadata when
    // it has any, and with one spelling chosen per author across the library.
    // Re-parsing the name here would throw that away, and only works while the
    // name still looks like "Title - Author".
    if (!index.readAuthor(record, author)) author.clear();
    // The stored title when the book gave one, the filename otherwise.
    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);
    if (fileName) index.readName(record, *fileName);
  }
  if (title.empty()) title = tr(STR_LIBRARY_UNKNOWN_TITLE);
  return true;
}

bool LibraryListActivity::recentTextViews(const size_t storeIndex, std::string_view& title,
                                          std::string_view& author) const {
  title = {};
  author = {};
  const auto& books = RECENT_BOOKS.getBooks();
  if (storeIndex >= books.size()) return false;
  const auto& book = books[storeIndex];
  if (SETTINGS.libraryUseMetadata && !book.title.empty()) {
    title = book.title;
  } else {
    title = book.path;
    const auto slash = title.find_last_of('/');
    if (slash != std::string_view::npos) title.remove_prefix(slash + 1);
    const auto dot = title.find_last_of('.');
    if (dot != std::string_view::npos && dot != 0) title = title.substr(0, dot);
  }
  if (SETTINGS.libraryUseMetadata) author = book.author;
  return true;
}

bool LibraryListActivity::recentTextFor(const size_t storeIndex, std::string& title, std::string& author) const {
  std::string_view titleView, authorView;
  if (!recentTextViews(storeIndex, titleView, authorView)) return false;
  title.assign(titleView);
  author.assign(authorView);
  return true;
}

bool LibraryListActivity::rowMetadataFor(const int entry, std::string& series, std::string& genre) {
  series.clear();
  genre.clear();
  uint16_t ordinal = 0xFFFF;
  if (entry < pinnedCount()) {
    if (entry < 0 || pinnedAscRows[entry] == 0xFFFF) return false;
    ordinal = index.ordinalForRow(library::SortOrder::RecentAsc, pinnedAscRows[entry]);
  } else {
    ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  }
  library::ClixRecord record{};
  return ordinal != 0xFFFF && index.readRecord(ordinal, record) && index.readSeries(record, series) &&
         index.readGenre(record, genre);
}

bool LibraryListActivity::handleCustomInput() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;

  if (lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    lockNextConfirmRelease = false;
    return true;
  }
  if (lockNextBackRelease && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    lockNextBackRelease = false;
    return true;
  }

  if (handleGridSwipe()) return true;
  return false;
}

bool LibraryListActivity::gridRequested() const {
  return recentGrid && !groupsCollapsed &&
         (((activeTabIndex == RECENT_TAB || historyView()) &&
           SETTINGS.recentBooksView == CrossPointSettings::RECENT_BOOKS_GRID) ||
          (activeTabIndex == TITLE_TAB && SETTINGS.libraryTitleCoverGrid));
}

bool LibraryListActivity::gridEnabled() const { return gridRequested() && recentGrid->pageSize() > 0; }

int LibraryListActivity::navigationPageSize() {
  if (gridRequested()) {
    const int page = recentGrid->pageSize();
    if (page > 0) return page;
  }
  return activeNav().inputPageRows();
}

bool LibraryListActivity::handleGridSwipe() {
  if (!gridEnabled()) return false;
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::None) return false;
  UiAppHost::routeTouch(mappedInput, true);
  RenderLock lock(*this);
  auto& nav = activeNav();
  const int page = recentGrid->pageSize();
  if (page <= 0) return false;
  const bool next = swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Up;
  const int last = std::max(0, (listCount() - 1) / page * page);
  nav.top = std::clamp(nav.top + (next ? page : -page), 0, last);
  // Keep physical Confirm on the visible page after a touch swipe. Selection
  // zero means the tabs have focus and must stay there.
  const int selected = nav.selected.load();
  if (selected > 0 && (selected <= nav.top || selected > nav.top + page)) nav.selected = nav.top + 1;
  nav.followOnBuild = false;
  requestUpdate();
  return true;
}

void LibraryListActivity::loop() {
  UiTabListActivity::loop();
  if (statisticsOpenFailed) {
    RenderLock lock(*this);
    statisticsOpenFailed = false;
    const char* options[] = {tr(STR_OK_BUTTON)};
    optionPopup.showMessage(tr(STR_READING_STATISTICS), tr(STR_LIBRARY_STATS_OPEN_ERROR), options, 1, 0, [](int) {});
    requestUpdate();
    return;
  }
  if (!gridEnabled() || optionPopup.isActive()) return;
  for (const auto button :
       {MappedInputManager::Button::Back, MappedInputManager::Button::Confirm, MappedInputManager::Button::NavNext,
        MappedInputManager::Button::NavPrevious, MappedInputManager::Button::Power}) {
    if (mappedInput.isPressed(button) || mappedInput.wasPressed(button) || mappedInput.wasReleased(button)) return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.isScreenTouchHeld(x, y) || mappedInput.wasScreenTouchReleased() ||
      mappedInput.wasSwipe() != MappedInputManager::SwipeDir::None)
    return;
  loadNextGridCover();
}

void LibraryListActivity::loadNextGridCover() {
  RenderLock lock(*this);
  if (!gridEnabled() || (!historyView() && !index.isOpen())) return;
  const int slot = recentGrid->nextCover();
  if (slot < 0) return;
  if (!rowPathFor(activeNav().top + slot, rowFileScratch)) {
    recentGrid->clearBook(slot);
    requestUpdate();
    return;
  }
  if (!recentGrid->matches(slot, library::clixPathHash(rowFileScratch.data(), rowFileScratch.size()))) return;
  // Source parsing and thumbnail generation need the card's reader handle.
  const bool reopenIndex = index.isOpen();
  index.close();
  const bool loaded = recentGrid->loadCover(slot, rowFileScratch);
  if (reopenIndex && !index.open(library::libraryIndexPath())) {
    if (historyView()) {
      std::fill(pinnedAscRows, pinnedAscRows + pinnedTotal, 0xFFFF);
      if (loaded) requestUpdate();
      return;
    }
    LOG_ERR("LIB", "cannot reopen index after thumbnail generation");
    filterFailed = true;
    filteredCount = 0;
    pinnedTotal = 0;
    closeRouting();
    requestUpdate();
    return;
  }
  if (loaded) requestUpdate();
}

bool LibraryListActivity::handleButtons() {
  const int count = listCount();

  // Every hold action fires at the threshold, mid-hold, including the ones
  // that open a dialog (remove-recent, delete). The release that follows is
  // armed as suppressed by wasLongPressed() and consumed globally by
  // ActivityManager::loop() before any activity runs, so it cannot land in
  // the freshly opened confirmation and select its default.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
    if (tabsFocused()) {
      if (!degraded) openSortPicker();
    } else if (count > 0) {
      onRowLongPress(selectedEntry());
    }
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBackAction();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (tabsFocused()) {
      stepTab(1);
      return true;
    }
    if (count > 0) activateIndex(selectedEntry());
    return true;
  }

  return false;
}

void LibraryListActivity::navigateButtons() {
  const int count = listCount();
  if (mappedInput.wasPressed(MappedInputManager::Button::NavNext) ||
      mappedInput.wasPressed(MappedInputManager::Button::NavPrevious)) {
    navigationStartedOnTabs = tabsFocused();
  }
  buttonNavigator.onNextPress([this, count] {
    if (count > 0) moveRingTo(ringPos() == count ? 1 : ringPos() + 1);
  });
  buttonNavigator.onPreviousPress([this, count] {
    if ((!navigationStartedOnTabs || degraded) && count > 0) {
      moveRingTo(ringPos() <= 1 ? count : ringPos() - 1);
    }
  });
  // Search is an activation: defer it so holding Previous can still step tabs.
  buttonNavigator.onPreviousRelease([this] {
    if (navigationStartedOnTabs && tabsFocused() && !degraded) openSearch();
  });
  // A held button steps tabs while the strip has focus (the base behaviour
  // Settings keeps) and page-jumps once the selection is down in the rows,
  // where fast travel through a long shelf is what a hold means.
  buttonNavigator.onNextContinuous([this, count] {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(1);
    } else if (count > 0) {
      const int page = navigationPageSize();
      moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, page) + 1);
    }
  });
  buttonNavigator.onPreviousContinuous([this, count] {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(-1);
    } else if (count > 0) {
      const int page = navigationPageSize();
      moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, page) + 1);
    }
  });
}

void LibraryListActivity::buildRows(UiScreen& screen) {
  auto& nav = activeNav();
  const int count = listCount();
  const bool authorGrouped = SETTINGS.libraryListExpanded && isAuthorSort(sortOrder);
  const bool metadataGrouped = SETTINGS.libraryListExpanded && isMetadataSort(sortOrder);
  const bool grouped = SETTINGS.libraryListExpanded && !isFlatSort(sortOrder);

  fui::ListProps props;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 1;
  if (!useTighterListRows(screen, props)) {
    props.rowGap =
        SETTINGS.libraryListExpanded ? std::max<int16_t>(screen.theme().listRowGap, 6) : screen.theme().listRowGap;
  }
  props.headerUnderline = false;
  syncTabListViewport(screen, props);

  // Keep one extra entry in the reusable window for a clipped trailing row.
  const size_t cap = static_cast<size_t>(nav.visibleRows > 0 ? nav.visibleRows : 1) + 1;
  if (winTitles.size() < cap) winTitles.resize(cap);
  if (winAuthors.size() < cap) winAuthors.resize(cap);
  if (!groupsCollapsed && grouped && winHeaders.size() < cap) winHeaders.resize(cap);
  winItems.clear();
  if (winItems.capacity() < cap) winItems.reserve(cap);

  int rows = 0;
  int headers = 0;
  uint32_t previousInitial = 0;
  std::string& rowFile = rowFileScratch;
  std::string& series = seriesScratch;
  std::string& genre = genreScratch;
  std::string& previousGroup = previousGroupScratch;
  previousGroup.clear();
  // Capture this after syncTabListViewport(), which may clamp nav.top.
  const int windowStart = static_cast<int>(props.topIndex);
  for (int entry = windowStart; entry < count && rows < static_cast<int>(cap); entry++) {
    std::string& title = winTitles[static_cast<size_t>(rows)];
    std::string& author = winAuthors[static_cast<size_t>(rows)];
    fui::ListItem item;
    if (groupsCollapsed) {
      const int bookEntry = groupStarts[entry];
      if (isAuthorSort(sortOrder)) {
        rowTextFor(bookEntry, title, author);
        formatAuthorHeading(author, title);
      } else if (isMetadataSort(sortOrder)) {
        rowMetadataFor(bookEntry, series, genre);
        formatMetadataHeading(isSeriesSort(sortOrder) ? series : genre, title);
      } else {
        formatInitialHeading(titleInitialFor(bookEntry), title);
      }
    } else {
      if (!rowTextFor(entry, title, author, &rowFile)) continue;
      if (metadataGrouped || SETTINGS.libraryShowSeries || SETTINGS.libraryShowGenre) {
        rowMetadataFor(entry, series, genre);
      } else {
        series.clear();
        genre.clear();
      }
      uint32_t initial = 0;
      bool startsGroup = false;
      if (authorGrouped) {
        startsGroup = rows == 0 || author != previousGroup;
        previousGroup = author;
      } else if (metadataGrouped) {
        library::foldInto(isSeriesSort(sortOrder) ? series : genre, metadataKeyScratch);
        startsGroup = rows == 0 || metadataKeyScratch != previousGroup;
        previousGroup = metadataKeyScratch;
      } else if (grouped) {
        initial = titleInitialFor(entry);
        startsGroup = rows == 0 || initial != previousInitial;
        previousInitial = initial;
      }
      if (startsGroup) {
        std::string& heading = winHeaders[static_cast<size_t>(headers++)];
        if (authorGrouped)
          formatAuthorHeading(author, heading);
        else if (metadataGrouped)
          formatMetadataHeading(isSeriesSort(sortOrder) ? series : genre, heading);
        else
          formatInitialHeading(initial, heading);
        item.sectionHeading = heading.c_str();
      }
      // Reuse the row's author storage after group identity has been captured.
      std::string& subtitle = author;
      if (authorGrouped) subtitle.clear();
      const auto append = [&subtitle](const std::string& text) {
        if (text.empty()) return;
        if (!subtitle.empty()) subtitle.append(" · ");
        subtitle.append(text);
      };
      if (SETTINGS.libraryShowSeries) append(series);
      if (SETTINGS.libraryShowGenre) append(genre);
      if (!subtitle.empty()) item.subtitle = subtitle.c_str();
    }

    item.label = title.c_str();
    // Group headings stay bare; every book row gets its file-type icon.
    if (!groupsCollapsed && !rowFile.empty()) item.icon = listIconFor(UITheme::getFileIcon(rowFile), 32);
    item.actionValue = static_cast<int16_t>(entry);
    winItems.push_back(item);
    rows++;
  }

  props.items = winItems.data();
  props.itemsWindowFirst = static_cast<uint16_t>(windowStart);
  props.itemsWindowCount = static_cast<uint16_t>(winItems.size());
#if FREEINK_CAP_TOUCH
  configureSwipeDelete(screen, props);
#endif
  screen.list(props);
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 2
  const int next = nav.drawnRows;
  const auto body = screen.body();
  LOG_DBG("LIB", "page tab=%d top=%d full=%d loaded=%d body=%d..%d next=%d title=%s", activeTabIndex, windowStart,
          nav.drawnRows, rows, body.y, body.bottom(),
          next < rows ? winItems[static_cast<size_t>(next)].actionValue : -1,
          next < rows ? winItems[static_cast<size_t>(next)].label : "<none>");
  LOG_DBG("LIB", "page first=%d title=%s", rows > 0 ? winItems[0].actionValue : -1,
          rows > 0 ? winItems[0].label : "<none>");
#endif
}

void LibraryListActivity::formatMetadataHeading(const std::string& value, std::string& out) const {
  if (value.empty()) {
    out = isSeriesSort(sortOrder) ? tr(STR_LIBRARY_UNKNOWN_SERIES) : tr(STR_LIBRARY_UNKNOWN_GENRE);
    return;
  }
  out = value;
}

void LibraryListActivity::formatInitialHeading(uint32_t initial, std::string& out) {
  out.clear();
  if (initial == 0) {
    out.push_back('#');
    return;
  }
  if (initial >= 'a' && initial <= 'z') initial -= 'a' - 'A';
  utf8AppendCodepoint(initial, out);
}

void LibraryListActivity::formatAuthorHeading(const std::string& author, std::string& out) const {
  out = author.empty() ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : author;
  if (author.empty() || sortOrder == library::SortOrder::AuthorFirstAsc ||
      sortOrder == library::SortOrder::AuthorFirstDesc)
    return;
  const size_t lastSpace = out.find_last_of(' ');
  if (lastSpace != std::string::npos && lastSpace + 1 < out.size()) {
    out = out.substr(lastSpace + 1) + ", " + out.substr(0, lastSpace);
  }
}

void LibraryListActivity::buildHeader(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();
  fui::HeaderProps header;
  header.title = headerTitle();
  header.titleText = theme.titleText;
  header.titleText.align = theme.headerTitleAlign;
  header.sidePadding = theme.headerSidePadding;
  header.minTouchSize = theme.minTouchSize;
  header.styles = theme.popup;
  if (header.styles.normal.border.kind == fui::PaintKind::None && theme.headerUnderline > 0) {
    header.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    header.styles.normal.borderWidth = theme.headerUnderline;
  }
  header.trailingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  header.borderEdges = fui::EdgeBottom;
  // Same battery/clock band as every GUI.drawHeader screen; the header
  // heights are unified across themes, so the buttons derive from the band.
  GUI.applyHeaderStatus(renderer, header);
  if (mappedInput.hasTouch()) {
    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    header.leadingAction = ACTION_BACK;
  }
  if (!degraded) {
    // Search and the sort picker share the existing two header actions.
    header.trailingIcon = fui::bitmapFromIcon(icon_search_32);
    header.trailingAction = ACTION_SEARCH;
    if (mappedInput.hasTouch()) {
      header.trailingAdjacentIcon = fui::bitmapFromIcon(icon_settings_32);
      header.trailingAdjacentAction = ACTION_SORT;
    }
    // Vertical placement comes from applyHeaderStatus: buttons center on the
    // unified band.
  }
  const auto frameRect = screen.frame().screen();
  // Header and tabs share a screen-relative boundary, independent of bezel insets.
  const fui::Rect band = BaseTheme::headerBand(renderer,
                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),
                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},
                                               header);
  fui::header(screen.frame(), band, header);
}

void LibraryListActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // The position readout owns the line above the hints; rows must not overlap
  // it.
  constexpr int READOUT_GAP = 4;  // the list's fold sits just above the readout's line box
  const int16_t readoutReserved = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + READOUT_GAP);
  const Rect area = UITheme::getContentArea(renderer);
  const auto bottomInset = static_cast<int16_t>(renderer.getScreenHeight() - area.y - area.height);
  buildHeader(screen);
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                  static_cast<int16_t>(bottomInset + metrics.buttonHintsHeight + readoutReserved), 0});

  if (!degraded) buildTabBar(screen);
  if (bookRowCount() == 0) {
    const char* message = tr(STR_LIBRARY_NO_RESULTS);
    if (filterFailed) {
      message = historyView() ? tr(STR_LIBRARY_HISTORY_SEARCH_LIMIT) : tr(STR_LIBRARY_FILTER_UNAVAILABLE);
    } else if (!filtersActive()) {
      message = tr(STR_LIBRARY_EMPTY);
    }
    screen.centeredText(message);
    return;
  }
  if (gridRequested() && buildGrid(screen)) return;
  buildRows(screen);
}

bool LibraryListActivity::buildGrid(UiScreen& screen) {
  if (!recentGrid->layout(screen)) return false;
  auto& nav = activeNav();
  const int count = listCount();
  const int page = recentGrid->pageSize();
  const int last = (count - 1) / page * page;
  int selected = nav.selected.load();
  if (selected > count) {
    const int clamped = count;
    nav.selected.compare_exchange_strong(selected, clamped);
    selected = std::min(selected, count);
  }
  if (nav.followOnBuild.exchange(false)) nav.top = selected > 0 ? (selected - 1) / page * page : 0;
  nav.top = std::clamp(nav.top / page * page, 0, last);
  const int visible = std::min(page, count - nav.top);
  for (int slot = 0; slot < LibraryCoverGrid::MAX_BOOKS; ++slot) {
    const int entry = nav.top + slot;
    if (slot >= visible || !rowPathFor(entry, rowFileScratch) ||
        !rowTextFor(entry, metadataKeyScratch, previousGroupScratch)) {
      recentGrid->clearBook(slot);
      continue;
    }
    recentGrid->setBook(slot, library::clixPathHash(rowFileScratch.data(), rowFileScratch.size()), metadataKeyScratch);
  }
  recentGrid->draw(screen, nav.top, visible, selected - 1, ACTION_ROW);
  nav.visibleRows = page;
  nav.drawnCount = count;
  nav.followPending = false;
  nav.onListRendered(static_cast<uint16_t>(nav.top), visible, selected > nav.top && selected <= nav.top + visible);
  return true;
}

// "12/69 books" at the bottom right: which book is selected, out of how many.
//
// NOT a page count. How many rows fit varies with the view (author headings
// consume band height), so a page total grows and shrinks as you scroll. The
// book position is stable by construction, and it answers the question the
// reader actually has: how far in am I, and how much is left.
void LibraryListActivity::drawPositionReadout() const {
  const int count = listCount();
  if (count <= 0) return;

  char buf[32];
  const char* positionFormat = groupsCollapsed ? tr(STR_LIBRARY_GROUP_POSITION) : tr(STR_LIBRARY_POSITION);
  snprintf(buf, sizeof(buf), positionFormat, selectedEntry() + 1, count);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getTextWidth(SMALL_FONT_ID, buf);
  // Bottom-right of the viewable area, clear of the bezel and rounded corner.
  const Rect area = UITheme::getContentArea(renderer);
  const int right = std::max(renderer.getScreenWidth() - area.x - area.width, bottomCornerClearance());
  const int x = renderer.getScreenWidth() - right - width - SIDE_PADDING;
  const int y = area.y + area.height - metrics.buttonHintsHeight - renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, x, y, buf, true);
}

const char* LibraryListActivity::headerTitle() const {
  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();
  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);
}

void LibraryListActivity::drawHoldHelp() const {
  if (mappedInput.hasTouch() || groupsCollapsed) return;
  const char* help = nullptr;
  if (tabsFocused() && !degraded)
    help = tr(STR_LIBRARY_HOLD_SORT);
  else if (!tabsFocused() && listCount() > 0)
    help = tr(STR_LIBRARY_HOLD_OPTIONS);
  if (!help) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const Rect area = UITheme::getContentArea(renderer);
  const int left = std::max(area.x, bottomCornerClearance());
  const int y = area.y + area.height - metrics.buttonHintsHeight - lineHeight;
  GUI.drawHelpText(renderer,
                   Rect{left + SIDE_PADDING, y, renderer.getScreenWidth() / 2 - left - SIDE_PADDING, lineHeight}, help);
}

// OptionPopup is a self-contained modal: it owns the whole frame (hints
// included) whenever it is up, mirroring the FileBrowser pattern.
void LibraryListActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}

void LibraryListActivity::drawFooter() {
  drawPositionReadout();
  drawHoldHelp();

  const bool backGoesHome = tabsFocused() && !groupsCollapsed && query.empty();
  const char* backLabel = backGoesHome ? tr(STR_HOME) : tr(STR_BACK);
  const char* confirmLabel = groupsCollapsed ? tr(STR_SELECT) : tr(STR_OPEN);
  const bool canSearch = tabsFocused() && !degraded;
  const auto labels = mappedInput.mapLabels(backLabel, tabsFocused() ? tr(STR_TOGGLE) : confirmLabel,
                                            canSearch ? tr(STR_SEARCH) : tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
