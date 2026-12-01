#pragma once

#include <AssetCatalog.h>
#include <AssetCompanionIndex.h>

#include <memory>
#include <string_view>

namespace assettransport {
// X4 Pro appends the board name after the upstream version. Personal test labels may mention RC fixes.
constexpr AssetCatalog::Channel channelForFirmware(std::string_view version) {
  using Channel = AssetCatalog::Channel;
  constexpr std::string_view boardSuffix = "-x4pro";
  if (version.ends_with(boardSuffix)) version.remove_suffix(boardSuffix.size());
  if (version.ends_with("-RC") || version.find("-rc+") != version.npos) return Channel::Rc;
  const auto rc = version.rfind("rc");
  if (rc == 0 || rc == version.npos) return Channel::Stable;
  const char before = version[rc - 1];
  if (before != '-' && (before < '0' || before > '9')) return Channel::Stable;
  // CrossPoint tags use 2.1.0rc and CrossInk uses v2.0.0-rc, -rc2, and -rc3.
  return version.substr(rc + 2).find_first_not_of("0123456789") == version.npos ? Channel::Rc : Channel::Stable;
}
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
