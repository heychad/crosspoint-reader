#pragma once
#include <HalStorage.h>

#include "BookMove.h"

namespace bookmove {
// Verify a caller's path lookup is still current after taking the render and storage locks.
Result moveIfUnchanged(const std::string& from, const std::string& to, const HalStorage::MutationSnapshot& snapshot);
}  // namespace bookmove
