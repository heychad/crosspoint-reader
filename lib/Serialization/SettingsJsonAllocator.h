#pragma once

#include "BoundedJsonAllocator.h"

namespace settingsrecovery {
using SettingsJsonAllocator = serialization::BoundedJsonAllocator<16384>;
}  // namespace settingsrecovery
