#pragma once

namespace usbserial {
enum class Event { None, Activity, Screenshot };
Event poll(bool home, bool reader);
void reset();
}  // namespace usbserial
