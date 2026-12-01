#pragma once

#include <HyphenationPack.h>

#include <array>

#include "activities/Activity.h"

class HyphenationPacksActivity final : public Activity {
 public:
  HyphenationPacksActivity(GfxRenderer& renderer, MappedInputManager& input)
      : Activity("HyphenationPacks", renderer, input) {}
  void onEnter() override;

 private:
  // EnumSelectionActivity borrows its parent's labels until the picker closes.
  std::array<std::string, hyphenation_pack::MAX_PACKS + 2> labels;
  void showMenu();
  void pickSource();
  void confirm(std::string path, std::string code);
  void showResult(hyphenation_pack::Result result);
};
