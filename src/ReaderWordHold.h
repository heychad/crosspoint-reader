#pragma once

#include <cstdint>

namespace wordhold {
// CrossInk stores these values in global JSON and version-17 book settings.
enum Choice : uint8_t { Lookup, Clip, Ask, UseGlobal };
}  // namespace wordhold
