#include "OnlinePackActivity.h"

#include <I18n.h>
#include <Memory.h>
#include <WiFi.h>
#include <strings.h>

#include <string_view>

#include "EnumSelectionActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/AssetPackStore.h"

namespace {
using namespace assettransport;
constexpr std::string_view version = CROSSPOINT_VERSION;
constexpr auto channel = version.ends_with("-RC") || version.find("-rc+") != version.npos
                             ? AssetCatalog::Channel::Rc
                             : AssetCatalog::Channel::Stable;
AssetCatalog::Selection selection(const AssetCatalog::Catalog& catalog, size_t i) {
  AssetCatalog::Selection result;
  static_cast<AssetCatalog::Metadata&>(result) = catalog;
  result.entry = catalog.entries[i];
  return result;
}
const char* label(const AssetCatalog::Entry& entry) {
  if (entry.name[0]) return entry.name;
  for (uint8_t i = 0; i < getLanguageCount(); ++i)
    if (!strcasecmp(LANGUAGE_CODES[i], entry.code)) return LANGUAGE_NAMES[i];
  return entry.code;
}
}  // namespace

void OnlinePackActivity::onEnter() {
  Activity::onEnter();
  initialWifiMode = WiFi.getMode();
  pending = Step::Catalog;
}

void OnlinePackActivity::connect(Step operation) {
  openedWifiPicker = true;
  if (!WiFi.enableSTA(true)) return failed(Result::Network, operation);
  auto picker = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!picker) return failed(Result::Memory, operation);
  startActivityForResult(std::move(picker), [this, operation](const ActivityResult& result) {
    if (result.isCancelled) return finish();
    pending = operation;
  });
}

void OnlinePackActivity::onExit() {
  if (openedWifiPicker && WiFi.getMode() != initialWifiMode) {
    if (!(initialWifiMode & WIFI_MODE_STA)) WiFi.disconnect(false);
    WiFi.mode(static_cast<wifi_mode_t>(initialWifiMode));
  }
  Activity::onExit();
}

bool OnlinePackActivity::pollCancel() {
  if (cancelled) return true;
  auto now = millis();
  if (uint32_t(now - lastPoll) < 20) return false;
  lastPoll = now;
  mappedInput.update(true);
  home = mappedInput.wasHomeGesture();
  cancelled = home || mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture();
  return cancelled;
}

void OnlinePackActivity::loop() {
  const auto operation = pending;
  if (operation == Step::Waiting) return;
  pending = Step::Waiting;
  cancelled = home = false;
  if (WiFi.status() != WL_CONNECTED) return connect(operation);
  {
    RenderLock lock(*this);
    downloading = operation == Step::Pack;
  }
  requestUpdateAndWait();
  Cancel cancel{[](void* ctx) { return static_cast<OnlinePackActivity*>(ctx)->pollCancel(); }, this};
  if (operation == Step::Catalog)
    listPacks(cancel);
  else
    download(cancel);
}

void OnlinePackActivity::listPacks(Cancel cancel) {
  catalog.reset();
  auto result = fetchCatalog(kind, channel, false, catalog, cancel);
  if (result != Result::Ok) return failed(result, Step::Catalog);
  size_t count = catalog->count;
  for (size_t i = 0; i < count; ++i) labels[i] = label(catalog->entries[i]);
  if (kind == AssetCatalog::Kind::Hyphenation) {
    std::unique_ptr<AssetCatalog::Catalog> supplement;
    result = fetchCatalog(kind, channel, true, supplement, cancel);
    if (result == Result::Ok && supplement->count == 1) {
      finnish = selection(*supplement, 0);
      labels[count++] = label(finnish.entry);
    } else if (result != Result::NotFound && result != Result::Ok)
      return failed(result, Step::Catalog);
  }
  if (!count) return failed(Result::NotFound, Step::Catalog);
  auto menu = makeUniqueNoThrow<EnumSelectionActivity>(renderer, mappedInput, StrId::STR_DOWNLOAD,
                                                       std::span<const char* const>(labels.data(), count), 0);
  if (!menu) return failed(Result::Memory, Step::Catalog);
  startActivityForResult(std::move(menu), [this, count](const ActivityResult& result) {
    const auto* choice = std::get_if<MenuResult>(&result.data);
    if (result.isCancelled || !choice || choice->action < 0 || size_t(choice->action) >= count) return finish();
    selected = size_t(choice->action) < catalog->count ? selection(*catalog, choice->action) : finnish;
    catalog.reset();
    pending = Step::Pack;
  });
}

void OnlinePackActivity::download(Cancel cancel) {
  std::string path;
  const auto status = assetstore::prepare(selected, path, cancel);
  if (status != Result::Ok) return failed(status, Step::Pack);
  ActivityResult result{FilePathResult{std::move(path)}};
  result.isCancelled = false;
  setResult(std::move(result));
  finish();
}

void OnlinePackActivity::failed(Result status, Step retry) {
  catalog.reset();
  if (status == Result::Cancelled) {
    if (home)
      onGoHome();
    else
      finish();
    return;
  }
  const char* msg = tr(STR_DOWNLOAD_FAILED);
  if (status == Result::NotFound) msg = tr(STR_ASSET_NOT_PUBLISHED);
  if (status == Result::Memory) msg = tr(STR_MEMORY_ERROR);
  if (status == Result::Invalid) msg = tr(STR_ASSET_VERIFY_FAILED);
  if (status == Result::WriteFailed) msg = tr(STR_ASSET_SD_FAILED);
  auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DOWNLOAD), msg, tr(STR_CANCEL),
                                                        tr(STR_RETRY));
  if (!dialog) return finish();
  startActivityForResult(std::move(dialog), [this, retry](const ActivityResult& response) {
    if (response.isCancelled) return finish();
    pending = retry;
  });
}

void OnlinePackActivity::render(RenderLock&&) {
  renderer.clearScreen();
  renderer.drawCenteredText(UI_10_FONT_ID, renderer.getScreenHeight() / 2,
                            downloading ? tr(STR_DOWNLOADING) : tr(STR_LOADING));
  const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
