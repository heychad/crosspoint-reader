#include "AssetCatalogTransport.h"

#include <Arduino.h>
#include <I18nPackSchema.h>
#include <Memory.h>
#include <SecureHttpClient.h>
#include <mbedtls/sha256.h>
#include <wolfssl/wolfcrypt/settings.h>

#include <cstring>

#include "PersonalUpdateTrust.h"
#include "VerifiedHttpResponse.h"
#include "WifiPowerSaveGuard.h"

#if defined(NO_ASN_TIME)
#error "Asset downloads require certificate date validation"
#endif

namespace assettransport {
namespace {
// GitHub Contents serves file bytes directly for this media type. No redirects or credentials.
constexpr char MENU[] = "https://api.github.com/repos/heychad/crosspoint-reader/contents/assets/";
constexpr char DICTIONARIES[] = "https://api.github.com/repos/uxjulia/crossink-assets/contents/assets/";
constexpr uint32_t MAX_REQUEST_MS = 120000;

Result stream(AssetCatalog::Kind kind, const char* path, size_t limit, Sink sink, void* context, Cancel cancel) {
  if (cancel.requested()) return Result::Cancelled;
  if (!verifiedhttp::clockReady()) return Result::Network;
  auto http = makeUniqueNoThrow<freeink::SecureHttpClient>();
  if (!http) return Result::Memory;
  const bool menu = kind == AssetCatalog::Kind::Translation;
  const std::string url = std::string(menu ? MENU : DICTIONARIES) + path + (menu ? "?ref=x4pro-assets" : "?ref=main");
  WifiPowerSaveGuard powerSave;
  if (!http->begin(url)) return Result::Network;
  http->setCACert(personalupdate::trust::GITHUB_ROOT);
  http->setFollowRedirects(0);
  http->setAllowRedirectDowngrade(false);
  http->setReuse(false);
  http->setTimeout(15000);
  http->setUserAgent("CrossPoint-X4Pro");
  http->addHeader("Accept", "application/vnd.github.raw+json");
  http->addHeader("Accept-Encoding", "identity");
  size_t received = 0;
  Result result = Result::Ok;
  const auto start = millis();
  const int status = http->GET(
      [&](const uint8_t* bytes, size_t count) {
        if (http->getStatus() != 200) return false;
        if ((!received && !verifiedhttp::validFraming(*http, limit)) || count > limit - received) {
          result = Result::Invalid;
          return false;
        }
        if (!sink(context, bytes, count)) {
          result = Result::WriteFailed;
          return false;
        }
        received += count;
        return true;
      },
      [&] {
        if (cancel.requested()) result = Result::Cancelled;
        return result != Result::Ok || millis() - start >= MAX_REQUEST_MS;
      });
  if (result != Result::Ok) return result;
  if (cancel.requested()) return Result::Cancelled;
  if (millis() - start >= MAX_REQUEST_MS || http->aborted()) return Result::Network;
  if (status == 404) return Result::NotFound;
  if (status != 200 || !http->responseComplete() || http->callbackAborted()) return Result::Network;
  return received && verifiedhttp::validFraming(*http, limit) &&
                 (!http->hasContentLength() || received == http->getContentLength())
             ? Result::Ok
             : Result::Invalid;
}

template <size_t N>
bool validDigest(const char (&value)[N]) {
  if (value[N - 1]) return false;
  for (size_t i = 0; i < N - 1; ++i)
    if (!((value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f'))) return false;
  return true;
}
}  // namespace

Result fetchCatalog(AssetCatalog::Kind kind, AssetCatalog::Channel channel, bool finnishSupplement,
                    std::unique_ptr<AssetCatalog::Catalog>& catalog, Cancel cancel) {
  AssetCatalog::Options options;
  options.expectedKind = kind;
  options.expectedChannel = channel;
  options.finnishSupplement = finnishSupplement;
  options.expectedSource = i18n_packs::SOURCE_SHA256;
  options.expectedKeyset = i18n_packs::KEYSET_SHA256;
  options.supportedTranslation = [](const char* code, void*) {
    for (uint8_t i = 0; i < getLanguageCount(); ++i)
      if (!std::strcmp(code, LANGUAGE_CODES[i])) return true;
    return false;
  };
  char path[AssetCatalog::MAX_CATALOG_PATH];
  if (!AssetCatalog::catalogPath(options, path, sizeof(path))) return Result::Invalid;
  auto candidate = makeUniqueNoThrow<AssetCatalog::Catalog>();
  if (!candidate) return Result::Memory;
  AssetCatalog::Parser parser(*candidate, options);
  const auto result = stream(
      kind, path, AssetCatalog::MAX_CATALOG_BYTES,
      [](void* ctx, const uint8_t* bytes, size_t n) {
        return static_cast<AssetCatalog::Parser*>(ctx)->feed(reinterpret_cast<const char*>(bytes), n);
      },
      &parser, cancel);
  if (parser.error()) return Result::Invalid;
  if (result != Result::Ok) return result;
  if (!parser.finish()) return Result::Invalid;
  catalog = std::move(candidate);
  return Result::Ok;
}

namespace {
Result verifiedFile(AssetCatalog::Kind kind, const char* path, size_t expectedBytes, const char* expectedHash,
                    Sink sink, void* context, Cancel cancel) {
  struct Payload {
    Sink sink;
    void* context;
    size_t received;
    mbedtls_sha256_context hash;
    ~Payload() { mbedtls_sha256_free(&hash); }
  } payload{sink, context, 0, {}};
  mbedtls_sha256_init(&payload.hash);
  if (mbedtls_sha256_starts(&payload.hash, 0) != 0) return Result::Invalid;
  auto result = stream(
      kind, path, expectedBytes,
      [](void* ctx, const uint8_t* bytes, size_t n) {
        auto& data = *static_cast<Payload*>(ctx);
        if (mbedtls_sha256_update(&data.hash, bytes, n) || !data.sink(data.context, bytes, n)) return false;
        data.received += n;
        return true;
      },
      &payload, cancel);
  if (result != Result::Ok) return result;
  uint8_t digest[32];
  if (payload.received != expectedBytes || mbedtls_sha256_finish(&payload.hash, digest)) return Result::Invalid;
  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(digest); ++i)
    if (expectedHash[2 * i] != digits[digest[i] >> 4] || expectedHash[2 * i + 1] != digits[digest[i] & 15])
      return Result::Invalid;
  return Result::Ok;
}
}  // namespace

Result fetchPayload(const AssetCatalog::Selection& selected, Sink sink, void* context, Cancel cancel) {
  const auto& entry = selected.entry;
  char path[AssetCatalog::MAX_CATALOG_PATH];
  if (!sink || !entry.bytes || entry.bytes > AssetCatalog::MAX_ASSET_BYTES || !validDigest(selected.revision) ||
      !validDigest(entry.sha256) || !AssetCatalog::immutableAssetPath(selected, entry, path, sizeof(path)))
    return Result::Invalid;
  return verifiedFile(selected.kind, path, entry.bytes, entry.sha256, sink, context, cancel);
}

Result fetchIndex(const AssetCatalog::Selection& selected, Index index, Sink sink, void* context, Cancel cancel) {
  if (!sink || !validDigest(selected.revision) || !std::memchr(selected.entry.code, 0, sizeof(selected.entry.code)))
    return Result::Invalid;
  AssetCompanionIndex::Options options{selected.kind, selected.entry.code, selected.revision,
                                       [](const AssetCompanionIndex::Reference&, void*) { return true; }, nullptr};
  auto parser = makeUniqueNoThrow<AssetCompanionIndex::Parser>(options);
  if (!parser) return Result::Memory;
  if (parser->error()) return Result::Invalid;
  struct IndexStage {
    AssetCompanionIndex::Parser& parser;
    Sink sink;
    void* context;
  } stage{*parser, sink, context};
  const std::string path =
      std::string("snapshots/") + selected.revision + (index == Index::Notices ? "/notices.json" : "/sources.json");
  const auto result = stream(
      selected.kind, path.c_str(), AssetCompanionIndex::MAX_INDEX_BYTES,
      [](void* ctx, const uint8_t* bytes, size_t size) {
        auto& stage = *static_cast<IndexStage*>(ctx);
        return stage.parser.feed(reinterpret_cast<const char*>(bytes), size) && stage.sink(stage.context, bytes, size);
      },
      &stage, cancel);
  if (parser->error()) return Result::Invalid;
  if (result != Result::Ok) return result;
  return parser->finish() ? Result::Ok : Result::Invalid;
}

Result fetchSource(const AssetCatalog::Selection& selected, const AssetCompanionIndex::Reference& source, Sink sink,
                   void* context, Cancel cancel) {
  if (!sink || !validDigest(selected.revision) || !validDigest(source.sha256) || !source.bytes ||
      source.bytes > AssetCompanionIndex::MAX_FILE_BYTES || !std::memchr(source.path, 0, sizeof(source.path)) ||
      !AssetCompanionIndex::validSourcePath(source.path, selected.revision))
    return Result::Invalid;
  return verifiedFile(selected.kind, source.path, source.bytes, source.sha256, sink, context, cancel);
}
}  // namespace assettransport
