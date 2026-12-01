#pragma once

#include <AssetCatalog.h>
#include <AssetCompanionIndex.h>

#include <memory>

namespace assettransport {
enum class Result { Ok, NotFound, Cancelled, Invalid, Memory, Network, WriteFailed };
struct Cancel {
  bool (*poll)(void*) = nullptr;
  void* context = nullptr;
  bool requested() const { return poll && poll(context); }
};
// Only replace the caller's catalog after the entire response parses.
Result fetchCatalog(AssetCatalog::Kind kind, AssetCatalog::Channel channel, bool finnishSupplement,
                    std::unique_ptr<AssetCatalog::Catalog>& catalog, Cancel cancel = {});
// Write to private staging only. Ok means the entire payload matched its declared length and SHA-256.
using Sink = bool (*)(void*, const uint8_t*, size_t);
Result fetchPayload(const AssetCatalog::Selection& selected, Sink sink, void* context, Cancel cancel = {});
enum class Index { Notices, Sources };
// Stage and validate the selected language's references before using any index bytes.
Result fetchIndex(const AssetCatalog::Selection& selected, Index index, Sink sink, void* context, Cancel cancel = {});
Result fetchSource(const AssetCatalog::Selection& selected, const AssetCompanionIndex::Reference& source, Sink sink,
                   void* context, Cancel cancel = {});
}  // namespace assettransport
