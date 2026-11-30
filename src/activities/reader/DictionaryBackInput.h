#pragma once

#include <Arduino.h>

#include "MappedInputManager.h"
#include "util/DictionaryCancel.h"

class DictionaryBackInput {
 public:
  explicit DictionaryBackInput(MappedInputManager& input)
      : input(input), lastUpdate(millis()), backOnEntry(input.wasReleased(MappedInputManager::Button::Back)) {}
  DictionaryCancel cancel{check, this};

 private:
  MappedInputManager& input;
  unsigned long lastUpdate;
  bool backOnEntry;

  static bool check(void* context) {
    auto& self = *static_cast<DictionaryBackInput*>(context);
    // Preserve Back if the main loop already sampled it on entry.
    if (self.backOnEntry) return true;
    const auto now = millis();
    if (now - self.lastUpdate < 10) return false;
    self.lastUpdate = now;
    self.input.update(true);
    return self.input.wasReleased(MappedInputManager::Button::Back);
  }
};
