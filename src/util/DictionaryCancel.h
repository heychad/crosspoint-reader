#pragma once

// A lookup owns this callback for the duration of its synchronous SD operations.
struct DictionaryCancel {
  bool (*check)(void*);
  void* context;
  bool stopped = false;

  static bool poll(DictionaryCancel* cancel) {
    if (!cancel) return false;
    if (!cancel->stopped) cancel->stopped = cancel->check(cancel->context);
    return cancel->stopped;
  }
};
