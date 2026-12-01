#include <AssetCatalogTransport.h>
#include <SecureHttpClient.h>
#include <TrustedTime.h>
#include <esp_wifi.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <string>

#include "PersonalUpdateTrust.h"

int64_t trustedtime::trustedNow() { return std::time(nullptr); }
bool trustedtime::syncNow(uint32_t) { return true; }

namespace {
using namespace assettransport;
using namespace faketransport;
using Channel = AssetCatalog::Channel;
static_assert(channelForFirmware("2.1.0rc-x4pro") == Channel::Rc);
static_assert(channelForFirmware("v2.0.0-rc3-x4pro") == Channel::Rc);
static_assert(channelForFirmware("v2.0.0-rc") == Channel::Rc);
static_assert(channelForFirmware("2.0.0-RC-x4pro") == Channel::Rc);
static_assert(channelForFirmware("2.0.0-rc+1234567-x4pro") == Channel::Rc);
static_assert(channelForFirmware("2.0.0-chad.3-test65-rc3-fixes-x4pro") == Channel::Stable);
static_assert(channelForFirmware("2.0.0-chad.3-test88-x4pro") == Channel::Stable);
static_assert(channelForFirmware("2.0.0-x4pro") == Channel::Stable);
std::string read(const char* path) {
  std::ifstream file(path, std::ios::binary);
  assert(file);
  return {std::istreambuf_iterator<char>(file), {}};
}
void respond(const std::string& bytes) {
  requests.clear();
  responses = {Response{}};
  responses[0].body = bytes;
  responses[0].width = 257;
}
bool capture(void* ctx, const uint8_t* data, size_t n) {
  static_cast<std::string*>(ctx)->append(reinterpret_cast<const char*>(data), n);
  return true;
}
}  // namespace

int checkPackStore(const char* fixtures, const char* group, const char* code);

int main(int argc, char** argv) {
  if (argc == 5 && std::string(argv[1]) == "store") return checkPackStore(argv[2], argv[3], argv[4]);
  assert(argc == 7);
  const bool menu = std::string(argv[1]) == "translation";
  const auto kind = menu ? AssetCatalog::Kind::Translation : AssetCatalog::Kind::Hyphenation;
  const auto channel = std::string(argv[2]) == "stable" ? AssetCatalog::Channel::Stable : AssetCatalog::Channel::Rc;
  const bool supplement = std::string(argv[3]) == "supplement";
  const auto document = read(argv[4]), bytes = read(argv[5]);
  std::unique_ptr<AssetCatalog::Catalog> catalog;
  auto fetch = [&] { return fetchCatalog(kind, channel, supplement, catalog); };
  respond(document);
  assert(fetch() == Result::Ok && catalog && catalog->count);
  const std::string base = menu ? "https://api.github.com/repos/heychad/crosspoint-reader/contents/assets/"
                                : "https://api.github.com/repos/uxjulia/crossink-assets/contents/assets/";
  const std::string ref = menu ? "?ref=x4pro-assets" : "?ref=main";
  std::string catalogPath = std::string("catalogs/") + argv[2] + "/";
  catalogPath += menu         ? std::string("translation/") + catalog->source + "/" + catalog->keyset + ".json"
                 : supplement ? "hyphenation/fi.json"
                              : "hyphenation.json";
  assert(requests.size() == 1 && requests[0].url == base + catalogPath + ref);
  assert(requests[0].follow == 0 && !requests[0].downgrade && requests[0].root == personalupdate::trust::GITHUB_ROOT);
  auto* previous = catalog.get();
  AssetCatalog::Selection selection;
  static_cast<AssetCatalog::Metadata&>(selection) = *catalog;
  for (size_t i = 0; i < catalog->count; ++i)
    if (std::string(argv[6]) == catalog->entries[i].code) selection.entry = catalog->entries[i];
  assert(selection.entry.bytes == bytes.size());
  respond(document.substr(0, document.size() / 2));
  assert(fetch() == Result::Invalid && catalog.get() == previous);
  respond(document);
  responses[0].complete = false;
  assert(fetch() == Result::Network && catalog.get() == previous);
  respond("missing");
  responses[0].status = 404;
  assert(fetch() == Result::NotFound && catalog.get() == previous);
  respond("redirect");
  responses[0].status = 302;
  assert(fetch() == Result::Network && requests.size() == 1);
  respond(document);
  responses[0].tlsOk = false;
  assert(fetch() == Result::Network && catalog.get() == previous);
  respond(document);
  responses[0].headers = {{"content-length", "999999"}};
  assert(fetch() == Result::Invalid);
  respond(document);
  unsigned polls = 0;
  assert(fetchCatalog(kind, channel, supplement, catalog,
                      {[](void* count) { return ++*static_cast<unsigned*>(count) == 4; }, &polls}) ==
         Result::Cancelled);
  assert(catalog.get() == previous);

  std::string output;
  auto payload = [&] {
    output.clear();
    return fetchPayload(selection, capture, &output);
  };
  respond(bytes);
  assert(payload() == Result::Ok && output == bytes);
  char path[AssetCatalog::MAX_CATALOG_PATH];
  assert(AssetCatalog::immutableAssetPath(selection, selection.entry, path, sizeof(path)));
  assert(requests[0].url == base + path + ref);
  respond(bytes);
  responses[0].body[0] ^= 1;
  assert(payload() == Result::Invalid);
  respond(bytes.substr(1));
  assert(payload() == Result::Invalid);
  respond(bytes + "x");
  assert(payload() == Result::Invalid && output.size() <= bytes.size());
  respond(bytes);
  assert(fetchPayload(selection, [](void*, const uint8_t*, size_t) { return false; }, nullptr) == Result::WriteFailed);
  respond(bytes);
  AssetCompanionIndex::Reference source;
  std::snprintf(source.path, sizeof(source.path), "snapshots/%s/source/firmware/LICENSE", selection.revision);
  std::strcpy(source.sha256, selection.entry.sha256);
  source.bytes = selection.entry.bytes;
  const auto indexBytes = std::string("{\"") + argv[1] + "\":{\"" + selection.entry.code +
                          "\":{\"files\":[{\"path\":\"" + source.path + "\",\"sha256\":\"" + source.sha256 +
                          "\",\"bytes\":" + std::to_string(source.bytes) + "}]}}}";
  for (auto index : {Index::Notices, Index::Sources}) {
    respond(indexBytes);
    output.clear();
    assert(fetchIndex(selection, index, capture, &output) == Result::Ok && output == indexBytes);
    assert(requests[0].url == base + "snapshots/" + selection.revision +
                                  (index == Index::Notices ? "/notices.json" : "/sources.json") + ref);
    respond(indexBytes.substr(0, indexBytes.size() - 1));
    assert(fetchIndex(selection, index, capture, &output) == Result::Invalid);
    respond(indexBytes);
    assert(fetchIndex(
               selection, index, [](void*, const uint8_t*, size_t) { return false; }, nullptr) == Result::WriteFailed);
  }
  respond(bytes);
  output.clear();
  assert(fetchSource(selection, source, capture, &output) == Result::Ok && output == bytes);
  assert(requests[0].url == base + source.path + ref);
  respond(bytes);
  responses[0].body.back() ^= 1;
  assert(fetchSource(selection, source, capture, &output) == Result::Invalid);
  respond(bytes);
  source.path[10] = source.path[10] == 'f' ? 'a' : 'f';
  assert(fetchSource(selection, source, capture, &output) == Result::Invalid && requests.empty());
  selection.entry.sha256[0] = '/';
  assert(payload() == Result::Invalid && requests.empty());
  assert(instances == 0 && powerSave == WIFI_PS_MIN_MODEM);
}
