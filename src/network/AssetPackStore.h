#pragma once

#include <string>

#include "AssetCatalogTransport.h"

namespace assetstore {
// Save a verified pack and its source and notice files. Return the pack path only after read-back.
assettransport::Result prepare(const AssetCatalog::Selection& selected, std::string& completedPath,
                               assettransport::Cancel cancel = {});
}  // namespace assetstore
