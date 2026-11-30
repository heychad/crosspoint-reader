#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

#include "./FileBrowserActivity.h"
#include "RecentBooksStore.h"
#include "activities/Activity.h"
#include "components/CoverGridHomeUi.h"
#include "components/OptionPopup.h"
#include "components/themes/minimal/HomeDashboardData.h"
#include "components/themes/minimal/HomeDashboardDetails.h"
#include "util/ButtonNavigator.h"

struct Rect;

class HomeActivity final : public Activity {
  std::unique_ptr<CoverGridHomeUi> coverGridUi;
  OptionPopup popup;
  ButtonNavigator buttonNavigator;
  int selectorIndex = 0;
#if defined(CROSSPOINT_EXPERIMENTAL_CAROUSEL)
  std::atomic<int> carouselCenterIndex{0};
  std::array<HomeDashboardData, 3> carouselData{};
#endif
  bool statisticsOpenFailed = false;
  bool recentsLoading = false;
  bool recentsLoaded = false;
  bool firstRenderDone = false;
#if defined(CROSSPOINT_EXPERIMENTAL_DEFERRED_AUTOMATION)
  bool deferredMoveNeedsReview = false;
  bool deferredMoveRetryPending = false;
  uint32_t deferredMoveRetryAt = 0;
  bool deferredMoveOverlayShown = false;
  static void showDeferredMove(void* context);
#endif
  bool hasOpdsServers = false;
  bool hasPlugins = false;
  // The home "library" slot (after Saved Items) shows Plugins when any plugin is
  // installed, otherwise OPDS. The index converters gate on its presence.
  bool hasLibrarySlot() const { return hasPlugins || hasOpdsServers; }
  bool hasContinueReading = false;
  HomeDashboardData dashboardData;
  HomeDashboardDetails dashboardDetails;
  bool coverRendered = false;      // Track if cover has been rendered once
  bool coverBufferStored = false;  // Track if cover buffer is stored
  uint8_t* coverBuffer = nullptr;  // HomeActivity's own buffer for cover image
  size_t coverBufferSize = 0;      // Bytes allocated to coverBuffer
  // Logical artwork region selected in render(). Compact themes cache only
  // the cover, while other themes retain their cover tile. Live compact
  // text and statistics are drawn after restoration.
  int coverRectX = 0;
  int coverRectY = 0;
  int coverRectW = 0;
  int coverRectH = 0;
  std::vector<RecentBook> recentBooks;
  const HomeMenuItem initialMenuItem;
  const bool cleanInitialRefresh;
  bool libraryFirstOnHome = false;

  // Convert HomeMenuItem to menu index (used in onEnter)
  static int menuItemToIndex(HomeMenuItem item, bool hasOpdsUrl, bool libraryFirst = false) {
    int i = 0;
    if (item == (libraryFirst ? HomeMenuItem::LIBRARY : HomeMenuItem::FILE_BROWSER)) return i;
    ++i;
    if (item == (libraryFirst ? HomeMenuItem::FILE_BROWSER : HomeMenuItem::LIBRARY)) return i;
    ++i;
    if (item == HomeMenuItem::SAVED_ITEMS) return i;
    ++i;
    if (item == HomeMenuItem::OPDS_BROWSER) return hasOpdsUrl ? i : 0;
    if (hasOpdsUrl) ++i;
    if (item == HomeMenuItem::FILE_TRANSFER) return i;
    ++i;
    if (item == HomeMenuItem::SETTINGS_MENU) return i;
    return 0;
  }

  // Convert menu index to HomeMenuItem (used in loop)
  static HomeMenuItem indexToMenuItem(int idx, bool hasOpdsUrl, bool libraryFirst = false) {
    int i = 0;
    if (idx == i++) return libraryFirst ? HomeMenuItem::LIBRARY : HomeMenuItem::FILE_BROWSER;
    if (idx == i++) return libraryFirst ? HomeMenuItem::FILE_BROWSER : HomeMenuItem::LIBRARY;
    if (idx == i++) return HomeMenuItem::SAVED_ITEMS;
    if (hasOpdsUrl && idx == i++) return HomeMenuItem::OPDS_BROWSER;
    if (idx == i++) return HomeMenuItem::FILE_TRANSFER;
    if (idx == i) return HomeMenuItem::SETTINGS_MENU;
    return HomeMenuItem::NONE;
  }
  void activateSelection();
  void showCompactMenu();
  void openCompactStatistics();
  void showNextCompactBook();
  bool handleCompactHome();
  void onRecentBookSelected(const std::string& path);
  void onFileBrowserOpen();
  void onLibraryOpen();
  void onSettingsOpen();
  void onFileTransferOpen();
  void onOpdsBrowserOpen();
  void onPluginsOpen();

  struct MenuPage {
    int top;
    int first;
    int count;
    int capacity;
  };
  MenuPage menuPage() const;
  int getMenuItemCount() const;
  int homeCoverTop() const;
  int homeCoverTileHeight() const;
  bool storeCoverBuffer();    // Store frame buffer for cover image
  bool restoreCoverBuffer();  // Restore frame buffer from stored cover
  void freeCoverBuffer();     // Free the stored cover buffer
  void loadRecentBooks(int maxBooks);
  void loadDashboardData();
  void loadRecentCovers(int coverHeight);
  void fillCoverGridFromLibrary();
  void resolveGridCoverPaths();
  void loadGridCover(RecentBook& book, int height, bool& showingLoading, Rect& popupRect);

 public:
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem initialMenuItemValue = HomeMenuItem::NONE, bool cleanInitialRefresh = false)
      : Activity("Home", renderer, mappedInput),
        initialMenuItem(initialMenuItemValue),
        cleanInitialRefresh(cleanInitialRefresh) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
};
