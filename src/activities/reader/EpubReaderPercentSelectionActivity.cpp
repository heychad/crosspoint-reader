#include "EpubReaderPercentSelectionActivity.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>
#include <array>
#include <cstdio>

#include "StablePageSelectionModel.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiSliderDialog.h"
#include "components/keyboard/key-grid.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_SLIDER = 1;
constexpr fui::ActionId ACTION_STEP = 2;
constexpr fui::ActionId ACTION_PAGE_KEY = 3;
constexpr fui::ActionId ACTION_OK = 4;
constexpr fui::ActionId ACTION_CANCEL = 6;
constexpr fui::ActionId ACTION_CHROME = 5;  // absorbs taps on the dialog body; no handler
// Fine/coarse step sizes for percent adjustments (buttons and -/+ tap zones).
constexpr int kSmallStep = 1;
constexpr int kLargeStep = 10;
}  // namespace

EpubReaderPercentSelectionActivity::EpubReaderPercentSelectionActivity(GfxRenderer& renderer,
                                                                       MappedInputManager& mappedInput,
                                                                       const PercentResult initial)
    : Activity("EpubReaderPercentSelection", renderer, mappedInput),
      UiAppHost(renderer),
      percent(initial.basisPoints) {}

EpubReaderPercentSelectionActivity::EpubReaderPercentSelectionActivity(GfxRenderer& renderer,
                                                                       MappedInputManager& mappedInput,
                                                                       const uint32_t initialPage,
                                                                       const uint32_t pageCount)
    : Activity("EpubReaderPercentSelection", renderer, mappedInput),
      UiAppHost(renderer),
      mode(Mode::StablePage),
      page(clampStablePage(initialPage, pageCount)),
      pageCount(pageCount) {}

void EpubReaderPercentSelectionActivity::onEnter() {
  Activity::onEnter();
  resetUi();
  if (mappedInput.hasTouch()) {
    app.on(ACTION_PAGE_KEY, &EpubReaderPercentSelectionActivity::onPageKey, this);
    app.on(
        ACTION_CANCEL,
        [](const fui::ActionEvent&, void* user) {
          auto* self = static_cast<EpubReaderPercentSelectionActivity*>(user);
          self->app.clearTapFlash();
          self->cancel();
        },
        this);
  }
  app.on(ACTION_SLIDER, &EpubReaderPercentSelectionActivity::onSliderEvent, this);
  app.on(ACTION_STEP, &EpubReaderPercentSelectionActivity::onStepEvent, this);
  app.on(ACTION_OK, &EpubReaderPercentSelectionActivity::onOkEvent, this);
  app.setScreen(&EpubReaderPercentSelectionActivity::percentScreen, this);
  // Set up rendering task and mark first frame dirty.
  requestUpdate();
}

void EpubReaderPercentSelectionActivity::onExit() { Activity::onExit(); }

void EpubReaderPercentSelectionActivity::adjustPercent(const int delta) {
  if (mode == Mode::StablePage) {
    page = adjustStablePage(selectedPage(), delta, pageCount);
    enteredPage = 0;
    requestUpdate();
    return;
  }
  // Wrap using a 100-value ring (0% and 100% are the same wrap point), but keep 100 as the
  // natural landing value when reached without crossing the boundary (e.g. 90 + 10 = 100).
  const int raw = percent.basisPoints() + delta * 100;
  if (raw > 0 && raw % 10000 == 0) {
    percent.set(10000);
  } else {
    percent.set(((raw % 10000) + 10000) % 10000);
  }
  requestUpdate();
}

void EpubReaderPercentSelectionActivity::onSliderEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<EpubReaderPercentSelectionActivity*>(user);
  if (event.dragPermille < 0) return;
  if (self->mode == Mode::StablePage) {
    self->page = stablePageFromPermille(event.dragPermille, self->pageCount);
    self->requestUpdate();
    return;
  }
  self->percent.set(static_cast<int>(event.dragPermille) * 10);
  self->requestUpdate();
}

void EpubReaderPercentSelectionActivity::onPageKey(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<EpubReaderPercentSelectionActivity*>(user);
  if (self->mode == Mode::Percent) {
    if (self->percent.edit(event.value)) self->requestUpdate();
    return;
  }
  if (event.value == -1) {
    self->enteredPage /= 10;
  } else {
    if (event.value < 0 || event.value > 9) return;
    const uint64_t candidate = static_cast<uint64_t>(self->enteredPage) * 10 + event.value;
    if (!candidate || candidate > self->pageCount) return;
    self->enteredPage = static_cast<uint32_t>(candidate);
  }
  self->requestUpdate();
}

void EpubReaderPercentSelectionActivity::onStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<EpubReaderPercentSelectionActivity*>(user)->adjustPercent(event.value * kSmallStep);
}

void EpubReaderPercentSelectionActivity::onOkEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<EpubReaderPercentSelectionActivity*>(user);
  self->app.clearTapFlash();  // the tap leaves this screen
  self->confirm();
}

void EpubReaderPercentSelectionActivity::cancel() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void EpubReaderPercentSelectionActivity::confirm() {
  if (mode == Mode::StablePage)
    setResult(PageResult{selectedPage()});
  else
    setResult(PercentResult{percent.basisPoints()});
  finish();
}

void EpubReaderPercentSelectionActivity::loop() {
  // Touch goes through the FreeInkApp: render() registered the slider and -/+ hit
  // rects; the slider follows the finger via InputDrag (dragPermille per held frame).
  // Runs before the Back handler because the release of a drag can also register as a
  // swipe (e.g. the left-edge rightward back gesture) — the drag must consume it so it
  // can't cancel the dialog or step the percent.
  const auto route = routeTouch(mappedInput, false, /*routeHeld=*/true);
  if (route.routed && app.invalidated()) requestUpdate();
  if (route) {
    if (route.event.dragPermille >= 0) draggingSlider = true;
    return;
  }
  if (routingReady() && draggingSlider) {
    // Drag ended (possibly off the slider): swallow the tap/swipe events it produced.
    if (!route.snap.touchHeld) draggingSlider = false;
    return;
  }
  // Back cancels, confirm selects, arrows adjust the percent.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    cancel();
    return;
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Right) {
    adjustPercent(kLargeStep);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Left) {
    adjustPercent(-kLargeStep);
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    confirm();
    return;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this] { adjustPercent(-kSmallStep); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this] { adjustPercent(kSmallStep); });

  // On edge-button boards (X3, X4 Pro) the side buttons sit on the left/right edges of the screen rather
  // than as a vertical up/down rocker (X4), so BTN_UP is physically the left button and BTN_DOWN the right
  // one. Flip the large-step direction there so the left button decreases and the right button increases.
  const int upDelta = gpio.hasEdgeSideButtons() ? -kLargeStep : kLargeStep;
  const int downDelta = gpio.hasEdgeSideButtons() ? kLargeStep : -kLargeStep;
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this, upDelta] { adjustPercent(upDelta); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down},
                                       [this, downDelta] { adjustPercent(downDelta); });
}

void EpubReaderPercentSelectionActivity::percentScreen(UiScreen& screen, void* user) {
  static_cast<EpubReaderPercentSelectionActivity*>(user)->buildPercentScreen(screen);
}

void EpubReaderPercentSelectionActivity::buildPageKeypad(UiScreen& screen) {
  // Digit layout adapted from CrossInk's stable-page touch drawer (MIT).
  static constexpr auto digitKeys = [](bool fractional) {
    return std::array<fui::KeyGridKey, 12>{{{.label = "1", .value = 1},
                                            {.label = "2", .value = 2},
                                            {.label = "3", .value = 3},
                                            {.label = "4", .value = 4},
                                            {.label = "5", .value = 5},
                                            {.label = "6", .value = 6},
                                            {.label = "7", .value = 7},
                                            {.label = "8", .value = 8},
                                            {.label = "9", .value = 9},
                                            {.label = fractional ? "." : nullptr, .value = -2, .enabled = fractional},
                                            {.label = "0", .value = 0},
                                            {.kind = fui::KeyKind::Delete, .value = -1}}};
  };
  static constexpr auto pageKeys = digitKeys(false), percentKeys = digitKeys(true);
  const auto& theme = screen.theme();
  const bool stable = mode == Mode::StablePage;
  screen.header(stable ? tr(STR_GO_TO_STABLE_PAGE) : tr(STR_GO_TO_PERCENT));
  addDialogCancelOk(screen, ACTION_CANCEL, ACTION_OK);
  char readout[32];
  if (stable) {
    snprintf(readout, sizeof(readout), "%lu / %lu", static_cast<unsigned long>(selectedPage()),
             static_cast<unsigned long>(pageCount));
    auto style = theme.titleText;
    style.align = fui::TextAlign::Center;
    screen.target().text(screen.takeTop(theme.rowHeight, theme.spaceMd), readout, style);
  } else {
    percent.format(readout, sizeof(readout));
    // The SDK row carries a style table. Keep it off the render-task stack.
    static fui::SliderRowProps slider;
    slider.value = readout;
    slider.sliderValue = percent.basisPoints();
    slider.max = 10000;
    slider.sliderAction = ACTION_SLIDER;
    slider.decrement = ACTION_STEP;
    slider.increment = ACTION_STEP;
    slider.valueText = theme.titleText;
    screen.sliderRow(slider, theme.rowHeight);
    slider.value = nullptr;
  }
  auto area = screen.body().inset({0, theme.spaceLg, theme.spaceMd, theme.spaceLg});
  fui::KeyGridProps grid;
  grid.keys = stable ? pageKeys.data() : percentKeys.data();
  grid.rows = 4;
  grid.cols = 3;
  grid.action = ACTION_PAGE_KEY;
  grid.inputMask = fui::InputTouch;
  grid.labelText = theme.bodyText;
  grid.labelText.align = fui::TextAlign::Center;
  grid.gap = theme.spaceSm;
  grid.minTouchSize =
      std::max<int16_t>(1, std::min<int16_t>({theme.minTouchSize, static_cast<int16_t>((area.width - 2 * grid.gap) / 3),
                                              static_cast<int16_t>((area.height - 3 * grid.gap) / 4)}));
  fui::keyGrid(screen.frame(), area, grid);
}

void EpubReaderPercentSelectionActivity::buildPercentScreen(UiScreen& screen) {
  if (mappedInput.hasTouch()) {
    buildPageKeypad(screen);
    return;
  }
  const bool stable = mode == Mode::StablePage;
  char readout[32];
  if (stable)
    snprintf(readout, sizeof(readout), "%lu/%lu", static_cast<unsigned long>(page),
             static_cast<unsigned long>(pageCount));
  else
    percent.format(readout, sizeof(readout));
  char maximum[16];
  snprintf(maximum, sizeof(maximum), "%lu", static_cast<unsigned long>(pageCount));
  char hint1[64];
  snprintf(hint1, sizeof(hint1), "%s %d%s", I18N.get(StrId::STR_STEP_HINT_FRONT), kSmallStep, stable ? "" : "%");
  char hint2[64];
  snprintf(hint2, sizeof(hint2), "%s %d%s", I18N.get(StrId::STR_STEP_HINT_SIDE), kLargeStep, stable ? "" : "%");

  UiSliderDialogSpec spec;
  spec.title = stable ? tr(STR_GO_TO_STABLE_PAGE) : tr(STR_GO_TO_PERCENT);
  spec.readout = readout;
  spec.value = stable ? stablePageToPermille(page, pageCount) : percent.basisPoints() / 10;
  spec.max = 1000;
  spec.minLabel = stable ? "1" : "0%";
  spec.maxLabel = stable ? maximum : "100%";
  spec.sliderAction = ACTION_SLIDER;
  spec.stepAction = ACTION_STEP;
  spec.okAction = ACTION_OK;
  spec.chromeAction = ACTION_CHROME;
  spec.hintLine1 = hint1;
  spec.hintLine2 = hint2;
  buildSliderDialogScreen(screen, uiTarget, mappedInput, spec);
}

void EpubReaderPercentSelectionActivity::render(RenderLock&&) {
  if (mappedInput.hasTouch()) {
    renderer.clearScreen();
    renderUi();
    renderer.displayBuffer();
    return;
  }
  // No clearScreen: the dialog is a popup — it dims the frame it opened over
  // and draws the card on top. Everything renders through the app so the
  // slider, -/+ zones, and Cancel/OK register touch hit rects.
  renderUi();

  // Button hints follow the current front button layout.
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), "-", "+");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer();
}
