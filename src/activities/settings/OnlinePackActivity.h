#pragma once

#include <array>

#include "activities/Activity.h"
#include "network/AssetCatalogTransport.h"

class OnlinePackActivity final : public Activity {
 public:
  OnlinePackActivity(GfxRenderer& renderer, MappedInputManager& input, AssetCatalog::Kind kind)
      : Activity("OnlinePack", renderer, input), kind(kind) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }
  bool allowsOnlinePluginDelivery() const override { return false; }

 private:
  enum class Step { Waiting, Catalog, Pack };
  AssetCatalog::Kind kind;
  Step pending = Step::Waiting;
  uint8_t initialWifiMode = 0;
  bool openedWifiPicker = false, downloading = false, cancelled = false, home = false;
  uint32_t lastPoll = 0;
  std::unique_ptr<AssetCatalog::Catalog> catalog;
  std::array<const char*, AssetCatalog::MAX_ENTRIES + 1> labels{};
  AssetCatalog::Selection selected{}, finnish{};
  void connect(Step operation);
  void listPacks(assettransport::Cancel cancel);
  void download(assettransport::Cancel cancel);
  void failed(assettransport::Result result, Step retry);
  bool pollCancel();
};
