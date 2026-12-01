#pragma once

#include <GfxRenderer.h>
#include <I18n.h>

#include "activities/UiListActivity.h"

class MappedInputManager;

/**
 * Activity for selecting UI language
 */
class LanguageSelectActivity final : public UiListActivity {
 public:
  explicit LanguageSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 private:
  int listCount() const override { return builtinCount + 1 + hasActivePack; }
  bool hasActivePack = false;
  void pickPack();
  void showMessage(const char* message);
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

  // Only the languages compiled into this build (custom_i18n_builtin_langs), not the whole enum.
  constexpr static uint8_t builtinCount = sizeof(SORTED_LANGUAGE_INDICES) / sizeof(SORTED_LANGUAGE_INDICES[0]);

  freeink::ui::ListItem rowItems[builtinCount + 2]{};
};
