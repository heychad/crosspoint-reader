#pragma once

namespace usbserial {
enum class Event { None, Activity, BookMoved, Screenshot };
Event poll(bool home, bool reader);
void reset();
// Called on the main task while the card is still mounted.
void cancelBeforeRawDrive();
}  // namespace usbserial
