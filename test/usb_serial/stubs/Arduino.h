#pragma once
#include <cstdint>
inline uint32_t serialTime;
inline uint32_t millis() { return serialTime; }
inline void delay(unsigned ms) { serialTime += ms; }
