#pragma once

class GfxRenderer;

namespace usbserial {
enum class Event { None, Activity, BookMoved, ProgressApplied, Screenshot };
Event poll(bool home, bool reader, GfxRenderer& renderer);
void reset();
// Called on the main task while the card is still mounted.
void cancelBeforeRawDrive();
}  // namespace usbserial
