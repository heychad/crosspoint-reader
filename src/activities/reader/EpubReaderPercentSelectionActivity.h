#pragma once

#include "MappedInputManager.h"
#include "ReaderPercentEntry.h"
#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include "util/ButtonNavigator.h"

class EpubReaderPercentSelectionActivity final : public Activity, private UiAppHost {
 public:
  explicit EpubReaderPercentSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                              PercentResult initial);
  EpubReaderPercentSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, uint32_t initialPage,
                                     uint32_t pageCount);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static void percentScreen(UiScreen& screen, void* user);
  static void onSliderEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onStepEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onOkEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onPageKey(const freeink::ui::ActionEvent& event, void* user);
  void buildPageKeypad(UiScreen& screen);
  void buildPercentScreen(UiScreen& screen);
  void cancel();
  void confirm();

  ReaderPercentEntry percent;
  enum class Mode { Percent, StablePage };
  Mode mode = Mode::Percent;
  uint32_t page = 0;
  uint32_t pageCount = 0;
  uint32_t enteredPage = 0;  // Zero means the picker still shows its starting page.
  uint32_t selectedPage() const { return enteredPage ? enteredPage : page; }

  ButtonNavigator buttonNavigator;

  // Swallow the swipe/tap fallout of a slider drag so its release can't trigger
  // the back gesture and cancel the dialog, or step the percent as a swipe.
  bool draggingSlider = false;

  // Change the current percent by a delta and wrap within bounds.
  void adjustPercent(int delta);
};
