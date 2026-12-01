#include "CrossPointWebServer.h"

#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <BookKey.h>
#include <Crypto.h>
#include <DeviceSecret.h>
#include <FsHelpers.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <HiddenItems.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <MD5Builder.h>
#include <Memory.h>
#include <ResumableFetch.h>
#include <SecureHttpClient.h>
#include <Utf8.h>
#include <Util.h>
#include <WiFi.h>
#include <WolfsslCrypto.h>
#include <base64.h>
#include <esp_efuse.h>
#include <esp_efuse_table.h>

#include "BookMoveWeb.h"
#include "ReaderBarEditor.h"
#include "personalization/DisplayDate.h"
#include "personalization/ReaderBarLabels.h"
#include "util/Utf8Validation.h"
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
#include <esp_random.h>

#include "EpubTimingWeb.h"
#include "FileChecksum.h"
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
#include <errno.h>
#include <esp_random.h>
#include <lwip/sockets.h>

#include "PluginDeviceId.h"
#include "sync/InventorySession.h"
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_STAGE) && \
    CROSSPOINT_EXPERIMENTAL_STAGE
#include "PluginDeviceId.h"
#include "sync/CopyPublication.h"
#include "sync/PreparePublication.h"
#include "sync/RecoveryPreview.h"
#include "sync/StageDigest.h"
#include "sync/StageInspect.h"
#include "sync/StageRequest.h"
#include "sync/StageWriter.h"
#if defined(CROSSPOINT_EXPERIMENTAL_PUBLISH) && CROSSPOINT_EXPERIMENTAL_PUBLISH
#include "sync/ArchivePublication.h"
#include "sync/EnsureParents.h"
#include "sync/TransferPublication.h"
#endif
#endif
#include <wolfssl/wolfcrypt/aes.h>
#include <wolfssl/wolfcrypt/hash.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "FontInstaller.h"
#include "OpdsServerStore.h"
#include "ProtectedPaths.h"
#include "SdCardFontSystem.h"
#include "SettingsList.h"
#include "WebDAVHandler.h"
#include "WifiCredentialStore.h"
#include "WifiPowerSaveGuard.h"
#include "html/FilesPageHtml.generated.h"
#include "html/FontsPageHtml.generated.h"
#include "html/HomePageHtml.generated.h"
#include "html/PluginsPageHtml.generated.h"
#include "html/RunnerPageHtml.generated.h"
#include "html/SettingsPageHtml.generated.h"
#include "html/assets/crosspoint_iconSvg.generated.h"
#include "html/assets/iconsSvg.generated.h"
#include "html/assets/webCss.generated.h"
#include "html/js/epub_optimizerJs.generated.h"
#include "html/js/jszip_minJs.generated.h"
#include "html/js/plugin_hostJs.generated.h"
#include "personalization/ReaderQuickBindings.h"
#include "util/BookCacheUtils.h"
#include "util/DictionaryRegistry.h"
#include "util/FirmwareIdentity.h"
#include "util/PluginHttp.h"
#include "util/PluginLocations.h"
#include "util/TaskWatchdog.h"
#include "util/UrlUtils.h"

static void sendStaticContent(WebServer* server, const char* data, size_t len, const char* etag,
                              const char* contentType);

namespace {
// Arduino's WebServer retains parsed request arguments until the next request.
// For JSON POSTs, that includes the complete "plain" body. Expose a narrowly
// scoped release operation so large request bodies do not remain resident
// between requests, and so outbound TLS can reuse that memory immediately.
class CrossPointHttpServer final : public WebServer {
 public:
  explicit CrossPointHttpServer(uint16_t port) : WebServer(port) {}

  void releaseRequestArguments() {
    if (_currentArgs) {
      delete[] _currentArgs;
      _currentArgs = nullptr;
    }
    _currentArgCount = 0;

    if (_postArgs) {
      delete[] _postArgs;
      _postArgs = nullptr;
    }
    _postArgsLen = 0;
  }
};

void releaseRequestArguments(WebServer* server) {
  static_cast<CrossPointHttpServer*>(server)->releaseRequestArguments();
}

constexpr uint16_t UDP_PORTS[] = {54982, 48123, 39001, 44044, 59678};
constexpr uint16_t LOCAL_UDP_PORT = 8134;

// Static pointer for WebSocket callback (WebSocketsServer requires C-style callback)
CrossPointWebServer* wsInstance = nullptr;

// WebSocket upload state
HalFile wsUploadFile;
String wsUploadFileName;
String wsUploadPath;
size_t wsUploadSize = 0;
size_t wsUploadReceived = 0;
unsigned long wsUploadStartTime = 0;
bool wsUploadInProgress = false;
uint8_t wsUploadClientNum = 255;  // 255 = no active upload client
size_t wsLastProgressSent = 0;
String wsLastCompleteName;
size_t wsLastCompleteSize = 0;
unsigned long wsLastCompleteAt = 0;

String normalizeWebPath(const String& inputPath) {
  if (inputPath.isEmpty() || inputPath == "/") {
    return "/";
  }
  std::string normalized = FsHelpers::normalisePath(inputPath.c_str());
  String result = normalized.c_str();
  if (result.isEmpty()) {
    return "/";
  }
  if (!result.startsWith("/")) {
    result = "/" + result;
  }
  if (result.length() > 1 && result.endsWith("/")) {
    result = result.substring(0, result.length() - 1);
  }
  return result;
}

bool isProtectedItemName(const String& name) {
  if (name.startsWith(".")) {
    return true;
  }
  for (const auto* item : FsHelpers::HIDDEN_ITEMS) {
    if (name.equals(item)) {
      return true;
    }
  }
  return false;
}

}  // namespace

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
struct CrossPointWebServer::InventoryWebState {
  std::unique_ptr<wirecheck::InventorySession> session;
  char token[33]{};
  char output[1024]{};
  unsigned long lastActivity = 0;
  bool first = true;
};

namespace {
constexpr unsigned long INVENTORY_IDLE_MS = 60000;
constexpr unsigned long INVENTORY_RESPONSE_MS = 120000;
constexpr unsigned long INVENTORY_WRITE_MS = 2000;
using InventoryActive = bool (*)(void*);

bool inventoryWrite(NetworkClient& client, const char* data, size_t length, InventoryActive active, void* context) {
  const unsigned long started = millis();
  while (length) {
    if (!active(context) || millis() - started >= INVENTORY_WRITE_MS) return false;
    const int descriptor = client.fd();
    if (descriptor < 0) return false;
    const int written = send(descriptor, data, length, MSG_DONTWAIT);
    if (written > 0) {
      if (static_cast<size_t>(written) > length) return false;
      data += written;
      length -= static_cast<size_t>(written);
    } else if (written == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      return false;
    } else {
      delay(5);
    }
    yield();
    resetTaskWatchdogIfSubscribed();
  }
  return true;
}

bool inventoryChunk(NetworkClient& client, const char* data, size_t length, InventoryActive active, void* context) {
  char header[24];
  const int count = snprintf(header, sizeof(header), "%lx\r\n", static_cast<unsigned long>(length));
  return count > 0 && static_cast<size_t>(count) < sizeof(header) &&
         inventoryWrite(client, header, static_cast<size_t>(count), active, context) &&
         inventoryWrite(client, data, length, active, context) && inventoryWrite(client, "\r\n", 2, active, context);
}
}  // namespace

void CrossPointWebServer::expireInventory() {
  if (inventory && millis() - inventory->lastActivity > INVENTORY_IDLE_MS) inventory.reset();
}

bool CrossPointWebServer::inventoryActive() const {
  return running && inventory && server && server->client().connected() &&
         millis() - inventory->lastActivity < INVENTORY_RESPONSE_MS && (!uploadCancelCheck || !uploadCancelCheck());
}

bool CrossPointWebServer::inventoryEmit(const wirecheck::DirectoryEntry& entry) {
  if (!inventoryActive()) return false;
  if (!wirecheck::InventorySession::includedName(entry.name)) return true;
  // DirectoryEnumerator has already rejected JSON control and escape bytes.
  const int length =
      snprintf(inventory->output, sizeof(inventory->output), "%s{\"name\":\"%s\",\"size\":%llu,\"isDirectory\":%s}",
               inventory->first ? "" : ",", entry.name, static_cast<unsigned long long>(entry.size),
               entry.directory ? "true" : "false");
  if (length < 0 || static_cast<size_t>(length) >= sizeof(inventory->output)) return false;
  const auto active = [](void* ctx) { return static_cast<CrossPointWebServer*>(ctx)->inventoryActive(); };
  if (!inventoryChunk(server->client(), inventory->output, static_cast<size_t>(length), active, this)) return false;
  inventory->first = false;
  return true;
}

void CrossPointWebServer::handleInventoryStart() {
  if (inventory) {
    server->send(409, "application/json", "{\"error\":\"inventory busy\"}");
    return;
  }
  auto state = makeUniqueNoThrow<InventoryWebState>();
  if (!state) {
    server->send(503, "application/json", "{\"error\":\"inventory unavailable\"}");
    return;
  }
  const wirecheck::InventorySession::Callbacks callbacks{
      this, [](void* ctx) { return static_cast<CrossPointWebServer*>(ctx)->inventoryActive(); },
      [](void* ctx, const wirecheck::DirectoryEntry& entry) {
        return static_cast<CrossPointWebServer*>(ctx)->inventoryEmit(entry);
      }};
  state->session = makeUniqueNoThrow<wirecheck::InventorySession>(Storage, callbacks);
  if (!state->session || !state->session->snapshotValid()) {
    server->send(503, "application/json", "{\"error\":\"inventory unavailable\"}");
    return;
  }
  uint8_t nonce[16];
  esp_fill_random(nonce, sizeof(nonce));
  static constexpr char hexDigits[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(nonce); ++i) {
    state->token[i * 2] = hexDigits[nonce[i] >> 4];
    state->token[i * 2 + 1] = hexDigits[nonce[i] & 15];
  }
  state->lastActivity = millis();
  snprintf(state->output, sizeof(state->output), "{\"token\":\"%s\"}", state->token);
  inventory = std::move(state);
  server->send(200, "application/json", inventory->output);
}

void CrossPointWebServer::handleInventoryDirectory() {
  if (!inventory || !server->hasArg("token") || server->arg("token") != inventory->token) {
    server->send(404, "application/json", "{\"error\":\"inventory unavailable\"}");
    return;
  }
  if (!server->hasArg("path") || !inventory->session->beginDirectory(server->arg("path").c_str())) {
    inventory.reset();
    server->send(409, "application/json", "{\"error\":\"inventory invalid\"}");
    return;
  }
  inventory->lastActivity = millis();
  inventory->first = true;
  NetworkClient& client = server->client();
  static constexpr char RESPONSE[] =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
      "Transfer-Encoding: chunked\r\nConnection: close\r\n"
      "Access-Control-Allow-Origin: *\r\n"
      "Access-Control-Allow-Methods: *\r\n"
      "Access-Control-Allow-Headers: *\r\n"
      "Cache-Control: no-store\r\n\r\n";
  static constexpr char START[] = "{\"entries\":[";
  const auto active = [](void* ctx) { return static_cast<CrossPointWebServer*>(ctx)->inventoryActive(); };
  bool ok = inventoryWrite(client, RESPONSE, sizeof(RESPONSE) - 1, active, this) &&
            inventoryChunk(client, START, sizeof(START) - 1, active, this);
  wirecheck::ScanResult result = wirecheck::ScanResult::Failed;
  if (ok) {
    do {
      result = inventory->session->step();
      yield();
      resetTaskWatchdogIfSubscribed();
    } while (result == wirecheck::ScanResult::Pending);
    ok = result == wirecheck::ScanResult::Complete && inventoryActive();
  }
  static constexpr char END[] = "],\"complete\":true}";
  if (ok)
    ok = inventoryChunk(client, END, sizeof(END) - 1, active, this) &&
         inventoryWrite(client, "0\r\n\r\n", 5, active, this);
  client.stop();
  if (!ok)
    inventory.reset();
  else
    inventory->lastActivity = millis();
}

void CrossPointWebServer::handleInventoryFinish() {
  if (!inventory || !server->hasArg("token") || server->arg("token") != inventory->token) {
    server->send(404, "application/json", "{\"error\":\"inventory unavailable\"}");
    return;
  }
  const bool valid = inventory->session->snapshotValid();
  inventory.reset();
  server->send(valid ? 200 : 409, "application/json", valid ? "{\"snapshotValid\":true}" : "{\"snapshotValid\":false}");
}

#endif

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
void CrossPointWebServer::handleInventoryIdentity() const {
  static constexpr char SCOPE[] = "xteink-book-sync";
  char id[65];
  JsonDocument response;
  if (pluginidentity::deviceId(SCOPE, sizeof(SCOPE) - 1, id, false))
    response["deviceId"] = id;
  else
    response["deviceId"] = nullptr;
  String result;
  serializeJson(response, result);
  server->send(200, "application/json", result);
}
#endif

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_STAGE) && \
    CROSSPOINT_EXPERIMENTAL_STAGE
bool CrossPointWebServer::syncStageIdentityValid() const {
  // The experimental sync client is native and sends no browser Origin.
  if (server->hasHeader("Origin")) return false;
  const String provided = server->arg("deviceId");
  char expected[65];
  return provided.length() == 64 && strlen(provided.c_str()) == 64 &&
         pluginidentity::deviceId(syncstage::ID_SCOPE, sizeof(syncstage::ID_SCOPE) - 1, expected, false) &&
         strcmp(provided.c_str(), expected) == 0;
}

void CrossPointWebServer::clearSyncStage() {
  if (syncStage) syncStage->abort();
  syncStage.reset();
  syncStageAttempted = syncStageRejected = false;
}

void CrossPointWebServer::handleSyncStage() {
  if (!running || !server) return;
  resetTaskWatchdogIfSubscribed();
  const HTTPUpload& incoming = server->upload();
  if (incoming.status == UPLOAD_FILE_START) {
    if (syncStageAttempted) {
      syncStageRejected = true;
      if (syncStage) syncStage->abort();
      return;
    }
    syncStageAttempted = true;
    const String size = server->arg("size");
    uint64_t expected = 0;
    if (!server->hasArg("path") || server->arg("path") != "/" || server->hasArg("overwrite") ||
        incoming.name != "file" || strlen(incoming.name.c_str()) != incoming.name.length() ||
        strlen(incoming.filename.c_str()) != incoming.filename.length() || !syncStageIdentityValid() ||
        strlen(size.c_str()) != size.length() || !syncstage::parseSize({size.c_str(), size.length()}, expected)) {
      syncStageRejected = true;
      return;
    }
    syncStage = makeUniqueNoThrow<StageWriter>(Storage);
    if (!syncStage || !syncStage->begin(incoming.filename.c_str(), expected)) syncStageRejected = true;
  } else if (incoming.status == UPLOAD_FILE_WRITE) {
    if (!syncStage || syncStageRejected || dropUploadIfCancelled() ||
        !syncStage->write(incoming.buf, incoming.currentSize)) {
      syncStageRejected = true;
      if (syncStage) syncStage->abort();
    }
  } else if (incoming.status == UPLOAD_FILE_END) {
    if (!syncStage || syncStageRejected || dropUploadIfCancelled() || !server->client().connected() ||
        !syncStage->finish()) {
      syncStageRejected = true;
      if (syncStage) syncStage->abort();
    }
  } else if (incoming.status == UPLOAD_FILE_ABORTED) {
    syncStageRejected = true;
    if (syncStage) syncStage->abort();
  }
}

void CrossPointWebServer::handleSyncStagePost() {
  const bool success = syncStageAttempted && !syncStageRejected && syncStage && syncStage->takeResult();
  clearSyncStage();
  server->send(success ? 200 : 400, "text/plain", success ? "Staged" : "Staging failed; a partial file may remain");
}

void CrossPointWebServer::handleSyncStageHash() {
  const String name = server->arg("name");
  const String size = server->arg("size");
  uint64_t expected = 0;
  if (strlen(name.c_str()) != name.length() || !syncstage::validName({name.c_str(), name.length()}) ||
      strlen(size.c_str()) != size.length() || !syncstage::parseSize({size.c_str(), size.length()}, expected) ||
      !syncStageIdentityValid()) {
    server->send(400, "text/plain", "Invalid stage verification request");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  uint8_t digest[32];
  const auto result = syncstage::hashStage(Storage, name.c_str(), expected, digest, tick, this);
  if (result == syncstage::DigestResult::Cancelled) {
    server->client().stop();
    return;
  }
  if (result != syncstage::DigestResult::Ok) {
    server->send(409, "text/plain", "Stage could not be verified");
    return;
  }
  constexpr char hex[] = "0123456789abcdef";
  char response[78] = "{\"sha256\":\"";
  constexpr size_t offset = sizeof("{\"sha256\":\"") - 1;
  for (size_t i = 0; i < sizeof(digest); ++i) {
    response[offset + i * 2] = hex[digest[i] >> 4];
    response[offset + i * 2 + 1] = hex[digest[i] & 15];
  }
  response[offset + 64] = '"';
  response[offset + 65] = '}';
  response[offset + 66] = '\0';
  server->send(200, "application/json", response);
}
void CrossPointWebServer::handleSyncStageInspect() {
  if (server->args() != 3 || !server->hasArg("name") || !server->hasArg("size") || !server->hasArg("deviceId") ||
      !syncStageIdentityValid()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const String name = server->arg("name"), size = server->arg("size");
  uint64_t expected = 0;
  if (strlen(name.c_str()) != name.length() || !syncstage::validName({name.c_str(), name.length()}) ||
      strlen(size.c_str()) != size.length() || !syncstage::parseSize({size.c_str(), size.length()}, expected)) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  uint8_t digest[32];
  switch (syncstage::inspectStage(Storage, name.c_str(), expected, digest, tick, this)) {
    case syncstage::StageInspectResult::Missing:
      server->send(200, "application/json", "{\"state\":\"missing\"}");
      return;
    case syncstage::StageInspectResult::WrongSize:
      server->send(200, "application/json", "{\"state\":\"wrong_size\"}");
      return;
    case syncstage::StageInspectResult::Complete: {
      constexpr char hex[] = "0123456789abcdef";
      char response[97] = "{\"state\":\"complete\",\"sha256\":\"";
      const size_t offset = strlen(response);
      for (size_t i = 0; i < sizeof(digest); ++i) {
        response[offset + 2 * i] = hex[digest[i] >> 4];
        response[offset + 2 * i + 1] = hex[digest[i] & 15];
      }
      response[offset + 64] = '"';
      response[offset + 65] = '}';
      response[offset + 66] = 0;
      server->send(200, "application/json", response);
      return;
    }
    case syncstage::StageInspectResult::Changed:
      server->send(409, "application/json", "{\"state\":\"changed\"}");
      return;
    case syncstage::StageInspectResult::Cancelled:
      server->client().stop();
      return;
    case syncstage::StageInspectResult::Invalid:
      server->send(400, "application/json", "{\"state\":\"invalid\"}");
      return;
    case syncstage::StageInspectResult::Unavailable:
      server->send(503, "application/json", "{\"state\":\"unavailable\"}");
      return;
  }
}

void CrossPointWebServer::handleSyncRecoveryPreview() {
  if (!syncStageIdentityValid()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  auto preview = makeUniqueNoThrow<syncpublish::RecoveryPreview>();
  if (!preview) {
    server->send(503, "application/json", "{\"state\":\"unavailable\"}");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  const auto result = syncpublish::previewRecovery(Storage, *preview, tick, this);
  if (result == syncpublish::PreviewResult::Cancelled) {
    server->client().stop();
    return;
  }
  if (result == syncpublish::PreviewResult::NoIntent) {
    server->send(200, "application/json", "{\"state\":\"none\"}");
    return;
  }
  if (result != syncpublish::PreviewResult::Observed) {
    const bool damaged = result == syncpublish::PreviewResult::Damaged;
    const bool changed = result == syncpublish::PreviewResult::Changed;
    server->send(damaged || changed ? 409 : 503, "application/json",
                 damaged   ? "{\"state\":\"damaged\"}"
                 : changed ? "{\"state\":\"changed\"}"
                           : "{\"state\":\"unavailable\"}");
    return;
  }
  JsonDocument response;
  response["state"] = "pending";
  response["stage"] = preview->stage.data();
  response["destination"] = preview->destination.data();
  response["size"] = preview->size;
  response["stageState"] = preview->stageState == syncpublish::StageState::Missing   ? "missing"
                           : preview->stageState == syncpublish::StageState::Matches ? "matches"
                                                                                     : "mismatch";
  response["copyState"] = preview->copyState == syncpublish::StageState::Missing   ? "missing"
                          : preview->copyState == syncpublish::StageState::Matches ? "matches"
                                                                                   : "mismatch";
  response["destinationState"] = preview->destinationState == syncpublish::DestinationState::Missing   ? "missing"
                                 : preview->destinationState == syncpublish::DestinationState::Matches ? "matches"
                                                                                                       : "mismatch";
  String body;
  if (response.overflowed() || !serializeJson(response, body)) {
    server->send(503, "application/json", "{\"state\":\"unavailable\"}");
    return;
  }
  server->send(200, "application/json", body);
}

void CrossPointWebServer::handleSyncPrepareIntent() {
  unsigned fields = 0;
  if (server->args() != 5) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  for (int i = 0; i < server->args(); ++i) {
    const String key = server->argName(i);
    const unsigned bit = key == "deviceId"      ? 1
                         : key == "stage"       ? 2
                         : key == "destination" ? 4
                         : key == "size"        ? 8
                         : key == "sha256"      ? 16
                                                : 0;
    if (!bit || (fields & bit)) {
      server->send(400, "application/json", "{\"state\":\"invalid\"}");
      return;
    }
    fields |= bit;
  }
  const String stage = server->arg("stage");
  const String destination = server->arg("destination");
  const String size = server->arg("size");
  const String hash = server->arg("sha256");
  uint64_t expected = 0;
  uint8_t digest[32];
  if (fields != 31 || !syncStageIdentityValid() || strlen(stage.c_str()) != stage.length() ||
      strlen(destination.c_str()) != destination.length() || strlen(size.c_str()) != size.length() ||
      strlen(hash.c_str()) != hash.length() || !syncstage::parseSize({size.c_str(), size.length()}, expected) ||
      !syncstage::parseDigest({hash.c_str(), hash.length()}, digest)) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  syncpublish::IntentView intent{
      {stage.c_str(), stage.length()}, {destination.c_str(), destination.length()}, expected, {}};
  memcpy(intent.digest.data(), digest, sizeof(digest));
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  const auto result = syncpublish::prepareVerifiedIntent(Storage, intent, tick, this);
  if (result == syncpublish::PreflightResult::Cancelled) {
    server->client().stop();
    return;
  }
  switch (result) {
    case syncpublish::PreflightResult::Prepared:
      server->send(200, "application/json", "{\"state\":\"prepared\"}");
      return;
    case syncpublish::PreflightResult::ExistingIntent:
      server->send(409, "application/json", "{\"state\":\"existing\"}");
      return;
    case syncpublish::PreflightResult::StageMissing:
      server->send(409, "application/json", "{\"state\":\"stage_missing\"}");
      return;
    case syncpublish::PreflightResult::HashMismatch:
      server->send(409, "application/json", "{\"state\":\"hash_mismatch\"}");
      return;
    case syncpublish::PreflightResult::ParentMissing:
      server->send(409, "application/json", "{\"state\":\"parent_missing\"}");
      return;
    case syncpublish::PreflightResult::NonCanonical:
      server->send(409, "application/json", "{\"state\":\"noncanonical_path\"}");
      return;
    case syncpublish::PreflightResult::DestinationPresent:
      server->send(409, "application/json", "{\"state\":\"destination_present\"}");
      return;
    case syncpublish::PreflightResult::ReservedState:
      server->send(409, "application/json", "{\"state\":\"destination_state_conflict\"}");
      return;
    case syncpublish::PreflightResult::Changed:
      server->send(409, "application/json", "{\"state\":\"changed\"}");
      return;
    case syncpublish::PreflightResult::Invalid:
      server->send(400, "application/json", "{\"state\":\"invalid\"}");
      return;
    case syncpublish::PreflightResult::Uncertain:
      server->send(503, "application/json", "{\"state\":\"uncertain\"}");
      return;
    default:
      server->send(503, "application/json", "{\"state\":\"unavailable\"}");
      return;
  }
}

void CrossPointWebServer::handleSyncCopy() {
  if (server->args() != 1 || server->argName(0) != "deviceId" || !syncStageIdentityValid()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  auto record = makeUniqueNoThrow<syncpublish::Record>();
  if (!record) {
    server->send(503, "application/json", "{\"state\":\"unavailable\"}");
    return;
  }
  size_t length = 0;
  const auto inspected = syncpublish::inspectIntent(Storage, *record, length);
  if (inspected != syncpublish::InspectResult::Valid) {
    const bool missing = inspected == syncpublish::InspectResult::Missing;
    const bool damaged = inspected == syncpublish::InspectResult::Damaged;
    server->send(missing || damaged ? 409 : 503, "application/json",
                 missing   ? "{\"state\":\"no_intent\"}"
                 : damaged ? "{\"state\":\"damaged\"}"
                           : "{\"state\":\"unavailable\"}");
    return;
  }
  syncpublish::IntentView intent{};
  if (!syncpublish::decode(record->data(), length, intent)) {
    server->send(409, "application/json", "{\"state\":\"damaged\"}");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  const auto result = syncpublish::copyVerifiedStage(Storage, intent, tick, this);
  if (result == syncpublish::CopyResult::Cancelled || result == syncpublish::CopyResult::CancelledPartial) {
    server->client().stop();
    return;
  }
  switch (result) {
    case syncpublish::CopyResult::Copied:
      server->send(200, "application/json", "{\"state\":\"copied\"}");
      return;
    case syncpublish::CopyResult::VerifiedExistingCopy:
      server->send(200, "application/json", "{\"state\":\"verified_existing_copy\"}");
      return;
    case syncpublish::CopyResult::ExistingCopy:
      server->send(409, "application/json", "{\"state\":\"copy_exists\"}");
      return;
    case syncpublish::CopyResult::NoIntent:
      server->send(409, "application/json", "{\"state\":\"no_intent\"}");
      return;
    case syncpublish::CopyResult::Conflict:
      server->send(409, "application/json", "{\"state\":\"conflict\"}");
      return;
    case syncpublish::CopyResult::Changed:
    case syncpublish::CopyResult::ChangedPartial:
      server->send(409, "application/json", "{\"state\":\"changed\"}");
      return;
    case syncpublish::CopyResult::Invalid:
      server->send(400, "application/json", "{\"state\":\"invalid\"}");
      return;
    case syncpublish::CopyResult::Uncertain:
      server->send(503, "application/json", "{\"state\":\"uncertain\"}");
      return;
    default:
      server->send(503, "application/json", "{\"state\":\"unavailable\"}");
      return;
  }
}
#if defined(CROSSPOINT_EXPERIMENTAL_PUBLISH) && CROSSPOINT_EXPERIMENTAL_PUBLISH
void CrossPointWebServer::handleSyncFinalize() {
  if (!experimentalPublicationEnabled) {
    server->send(403, "application/json", "{\"state\":\"disabled\"}");
    return;
  }
  if (server->args() != 1 || server->argName(0) != "deviceId" || !syncStageIdentityValid()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  const auto result = syncpublish::finalizeFromTransferActivity(Storage, tick, this);
  switch (result) {
    case syncpublish::FinalizeResult::Published:
      server->send(200, "application/json", "{\"state\":\"published\"}");
      return;
    case syncpublish::FinalizeResult::MatchingDestination:
      server->send(200, "application/json", "{\"state\":\"matching_destination\"}");
      return;
    case syncpublish::FinalizeResult::Cancelled:
      server->client().stop();
      return;
    case syncpublish::FinalizeResult::NoIntent:
      server->send(409, "application/json", "{\"state\":\"no_intent\"}");
      return;
    case syncpublish::FinalizeResult::Conflict:
      server->send(409, "application/json", "{\"state\":\"conflict\"}");
      return;
    case syncpublish::FinalizeResult::Changed:
      server->send(409, "application/json", "{\"state\":\"changed\"}");
      return;
    case syncpublish::FinalizeResult::Unavailable:
      server->send(503, "application/json", "{\"state\":\"unavailable\"}");
      return;
    case syncpublish::FinalizeResult::Uncertain:
      server->send(503, "application/json", "{\"state\":\"uncertain\"}");
      return;
  }
}
void CrossPointWebServer::handleSyncArchive() {
  if (!experimentalPublicationEnabled) {
    server->send(403, "application/json", "{\"state\":\"disabled\"}");
    return;
  }
  if (server->args() != 2 || !server->hasArg("stage") || !server->hasArg("deviceId") || !syncStageIdentityValid()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const String stage = server->arg("stage");
  if (strlen(stage.c_str()) != stage.length() || !syncstage::validName(stage.c_str())) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  switch (syncpublish::archiveVerifiedIntent(Storage, stage.c_str(), tick, this)) {
    case syncpublish::ArchiveResult::Archived:
      server->send(200, "application/json", "{\"state\":\"archived\"}");
      return;
    case syncpublish::ArchiveResult::AlreadyArchived:
      server->send(200, "application/json", "{\"state\":\"already_archived\"}");
      return;
    case syncpublish::ArchiveResult::Cancelled:
      server->client().stop();
      return;
    case syncpublish::ArchiveResult::NoIntent:
      server->send(409, "application/json", "{\"state\":\"no_intent\"}");
      return;
    case syncpublish::ArchiveResult::Conflict:
      server->send(409, "application/json", "{\"state\":\"conflict\"}");
      return;
    case syncpublish::ArchiveResult::Changed:
      server->send(409, "application/json", "{\"state\":\"changed\"}");
      return;
    case syncpublish::ArchiveResult::Unavailable:
      server->send(503, "application/json", "{\"state\":\"unavailable\"}");
      return;
    case syncpublish::ArchiveResult::Uncertain:
      server->send(503, "application/json", "{\"state\":\"uncertain\"}");
      return;
  }
}
void CrossPointWebServer::handleSyncEnsureParents() {
  if (!experimentalPublicationEnabled) {
    server->send(403, "application/json", "{\"state\":\"disabled\"}");
    return;
  }
  if (server->args() != 2 || !server->hasArg("destination") || !server->hasArg("deviceId") ||
      !syncStageIdentityValid()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const String destination = server->arg("destination");
  if (strlen(destination.c_str()) != destination.length()) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const auto tick = [](void* opaque) {
    auto& self = *static_cast<CrossPointWebServer*>(opaque);
    if (!self.running || !self.server || !self.server->client().connected() ||
        (self.uploadCancelCheck && self.uploadCancelCheck()))
      return false;
    resetTaskWatchdogIfSubscribed();
    yield();
    return true;
  };
  const auto result = syncpublish::ensureParents(Storage, {destination.c_str(), destination.length()}, tick, this);
  if (result.state == syncpublish::ParentState::Cancelled) {
    server->client().stop();
    return;
  }
  const char* state = "unavailable";
  int code = 503;
  switch (result.state) {
    case syncpublish::ParentState::Ready:
      state = "ready";
      code = 200;
      break;
    case syncpublish::ParentState::Conflict:
      state = "conflict";
      code = 409;
      break;
    case syncpublish::ParentState::Changed:
      state = "changed";
      code = 409;
      break;
    case syncpublish::ParentState::Invalid:
      state = "invalid";
      code = 400;
      break;
    case syncpublish::ParentState::Uncertain:
      state = "uncertain";
      break;
    case syncpublish::ParentState::Unavailable:
      break;
    case syncpublish::ParentState::Cancelled:
      return;
  }
  char body[80];
  snprintf(body, sizeof(body), "{\"state\":\"%s\",\"created\":%u}", state, result.created);
  server->send(code, "application/json", body);
}
#endif
#endif

// File listing page template - now using generated headers:
// - HomePageHtml (from html/HomePage.html)
// - FilesPageHeaderHtml (from html/FilesPageHeader.html)
// - FilesPageFooterHtml (from html/FilesPageFooter.html)
CrossPointWebServer::CrossPointWebServer() {}

CrossPointWebServer::~CrossPointWebServer() { stop(); }

void CrossPointWebServer::begin() {
  if (running) {
    LOG_DBG("WEB", "Web server already running");
    return;
  }

  // Check if we have a valid network connection (either STA connected or AP mode)
  const wifi_mode_t wifiMode = WiFi.getMode();
  const bool isStaConnected = (wifiMode & WIFI_MODE_STA) && (WiFi.status() == WL_CONNECTED);
  const bool isInApMode = (wifiMode & WIFI_MODE_AP) && (WiFi.softAPgetStationNum() >= 0);  // AP is running

  if (!isStaConnected && !isInApMode) {
    LOG_DBG("WEB", "Cannot start webserver - no valid network (mode=%d, status=%d)", wifiMode, WiFi.status());
    return;
  }

  // Store AP mode flag for later use (e.g., in handleStatus)
  apMode = isInApMode;

  LOG_DBG("WEB", "[MEM] Free heap before begin: %d bytes", ESP.getFreeHeap());
  LOG_DBG("WEB", "Network mode: %s", apMode ? "AP" : "STA");

  LOG_DBG("WEB", "Creating web server on port %d...", port);
  server.reset(new CrossPointHttpServer(port));

  // Disable WiFi sleep to improve responsiveness and prevent 'unreachable' errors.
  // This is critical for reliable web server operation on ESP32.
  WiFi.setSleep(false);
  // Default varies by ESP32 core version. The activity's loss-recovery loop
  // relies on driver retries during transient disconnects.
  WiFi.setAutoReconnect(true);

  // Note: WebServer class doesn't have setNoDelay() in the standard ESP32 library.
  // We rely on disabling WiFi sleep for responsiveness.

  LOG_DBG("WEB", "[MEM] Free heap after WebServer allocation: %d bytes", ESP.getFreeHeap());

  if (!server) {
    LOG_ERR("WEB", "Failed to create WebServer!");
    return;
  }

  // Add Access-Control-Allow-* headers to every response so web-based clients
  // and PWAs on other origins can use the HTTP API. Preflight OPTIONS requests
  // are answered in handleNotFound().
  server->enableCORS(true);

  // Redirect captive-portal checks to the home page so the OS opens it (see
  // https://en.wikipedia.org/wiki/Captive_portal#Detection). This runs before
  // the handlers because WebDAV claims every GET. Checks are GET or HEAD; other
  // methods are never redirected, as their body is already handled by then.
  // Host comes from the collected headers: hostHeader() keeps the last value.
  if (apMode) {
    server->addMiddleware([](WebServer& s, Middleware::Callback next) {
      const bool check = s.method() == HTTP_GET || s.method() == HTTP_HEAD;
      if (!check || !UrlUtils::isForeignHost(s.header("Host").c_str())) return next();
      s.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/", true);
      s.send(302, "text/plain", "");
      return true;
    });
  }

  if (!apMode) {
    server->addMiddleware([this](WebServer&, Middleware::Callback next) {
      const bool handled = next();
      lastHttpRequestAt = millis();
      return handled;
    });
  }

  // Setup routes
  LOG_DBG("WEB", "Setting up routes...");
  auto recoveryGuard = makeUniqueNoThrow<bookmove::RecoveryGuard>();
  if (!recoveryGuard) {
    LOG_ERR("WEB", "Cannot allocate book-move recovery guard");
    server.reset();
    return;
  }
  server->addHandler(recoveryGuard.release());
  server->on("/api/books/move/recover", HTTP_POST, [this] { bookmove::sendResult(*server, bookmove::recover()); });
  server->on("/", HTTP_GET, [this] { handleRoot(); });
  server->on("/files", HTTP_GET, [this] { handleFileList(); });
  server->on("/js/jszip.min.js", HTTP_GET, [this] { handleJszip(); });
  server->on("/js/epub-optimizer.js", HTTP_GET, [this] {
    sendStaticContent(server.get(), epub_optimizerJs, sizeof(epub_optimizerJs), epub_optimizerJsETag,
                      "application/javascript");
  });
  server->on("/js/plugin-host.js", HTTP_GET, [this] {
    sendStaticContent(server.get(), plugin_hostJs, sizeof(plugin_hostJs), plugin_hostJsETag, "application/javascript");
  });

  server->on("/assets/web.css", HTTP_GET,
             [this] { sendStaticContent(server.get(), webCss, sizeof(webCss), webCssETag, "text/css"); });
  server->on("/assets/icons.svg", HTTP_GET,
             [this] { sendStaticContent(server.get(), iconsSvg, sizeof(iconsSvg), iconsSvgETag, "image/svg+xml"); });
  server->on("/assets/crosspoint-icon.svg", HTTP_GET, [this] {
    sendStaticContent(server.get(), crosspoint_iconSvg, sizeof(crosspoint_iconSvg), crosspoint_iconSvgETag,
                      "image/svg+xml");
  });

  server->on("/api/status", HTTP_GET, [this] { handleStatus(); });
#if FREEINK_DEVICE_X4PRO
  server->on("/api/diagnostics/epub-timings", HTTP_GET, [this] { epubtiming::sendMeasurements(*server); });
#endif
  server->on("/api/files", HTTP_GET, [this] { handleFileListData(); });
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_STAGE) && \
    CROSSPOINT_EXPERIMENTAL_STAGE
  server->on("/api/sync/stage", HTTP_POST, [this] { handleSyncStagePost(); }, [this] { handleSyncStage(); });
  server->on("/api/sync/stage-hash", HTTP_GET, [this] { handleSyncStageHash(); });
  server->on("/api/sync/stage-inspect", HTTP_GET, [this] { handleSyncStageInspect(); });
  server->on("/api/sync/recovery-preview", HTTP_GET, [this] { handleSyncRecoveryPreview(); });
  server->on("/api/sync/prepare-intent", HTTP_POST, [this] { handleSyncPrepareIntent(); });
  server->on("/api/sync/copy", HTTP_POST, [this] { handleSyncCopy(); });
#if defined(CROSSPOINT_EXPERIMENTAL_PUBLISH) && CROSSPOINT_EXPERIMENTAL_PUBLISH
  server->on("/api/sync/finalize", HTTP_POST, [this] { handleSyncFinalize(); });
  server->on("/api/sync/archive", HTTP_POST, [this] { handleSyncArchive(); });
  server->on("/api/sync/ensure-parents", HTTP_POST, [this] { handleSyncEnsureParents(); });
#endif
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
  server->on("/api/sync/inventory/start", HTTP_POST, [this] { handleInventoryStart(); });
  server->on("/api/sync/inventory/files", HTTP_GET, [this] { handleInventoryDirectory(); });
  server->on("/api/sync/inventory/finish", HTTP_POST, [this] { handleInventoryFinish(); });
  server->on("/api/sync/identity", HTTP_GET, [this] { handleInventoryIdentity(); });
#endif
  server->on("/download", HTTP_GET, [this] { handleDownload(); });
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
  server->on("/api/files/checksum", HTTP_POST, [this] { handleFileChecksumStart(); });
  server->on("/api/files/checksum", HTTP_GET, [this] { handleFileChecksumStatus(); });
  server->on("/api/files/checksum/cancel", HTTP_POST, [this] { handleFileChecksumCancel(); });
#endif

  // Upload endpoint with special handling for multipart form data
  server->on("/upload", HTTP_POST, [this] { handleUploadPost(upload); }, [this] { handleUpload(upload); });

  // Create folder endpoint
  server->on("/mkdir", HTTP_POST, [this] { handleCreateFolder(); });

  // Rename file endpoint
  server->on("/rename", HTTP_POST, [this] { handleRename(); });

  // Move file endpoint
  server->on("/move", HTTP_POST, [this] { handleMove(); });

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
  server->on("/api/book-deletions/check", HTTP_GET, [this] {
    const String held = server->arg("path");
    const String previous = server->arg("previous");
    const bool ready = held == normalizeWebPath(held) &&
                       (previous.isEmpty() || previous == normalizeWebPath(previous)) &&
                       bookDeletionReceiptReady(held.c_str(), previous.c_str(), fileChecksum.get());
    server->send(200, "application/json", ready ? "{\"ready\":true}" : "{\"ready\":false}");
  });
  server->on("/api/book-deletions/acknowledge", HTTP_POST, [this] {
    const String held = server->arg("path");
    const bool removed = held == normalizeWebPath(held) && acknowledgeBookDeletion(held.c_str(), fileChecksum.get());
    server->send(removed ? 200 : 409, "application/json", removed ? "{\"removed\":true}" : "{\"removed\":false}");
  });
#endif
  // Delete file/folder endpoint
  server->on("/delete", HTTP_POST, [this] { handleDelete(); });

  // Settings endpoints
  server->on("/settings", HTTP_GET, [this] { handleSettingsPage(); });
  server->on("/api/settings", HTTP_GET, [this] { handleGetSettings(); });
  server->on("/api/settings", HTTP_POST, [this] { handlePostSettings(); });
  server->on("/api/reader-bars", HTTP_GET, [this] { handleGetReaderBars(); });
  server->on("/api/reader-bars", HTTP_POST, [this] { handlePostReaderBars(); });

  // Font management endpoints
  server->on("/fonts", HTTP_GET, [this] { handleFontsPage(); });
  server->on("/api/fonts", HTTP_GET, [this] { handleFontList(); });
  server->on("/api/fonts/upload", HTTP_POST, [this] { handleFontUpload(); }, [this] { handleFontUploadData(); });
  server->on("/api/fonts/delete", HTTP_POST, [this] { handleFontDelete(); });

  // OPDS server endpoints
  server->on("/api/opds", HTTP_GET, [this] { handleGetOpdsServers(); });
  server->on("/api/opds", HTTP_POST, [this] { handlePostOpdsServer(); });
  server->on("/api/opds/delete", HTTP_POST, [this] { handleDeleteOpdsServer(); });

  // Browser-side plugins (JS on the SD card) + their generic capabilities.
  server->on("/api/plugins", HTTP_GET, [this] { handlePluginList(); });
  server->on("/plugin", HTTP_GET, [this] { handlePluginFile(); });
  server->on("/plugins", HTTP_GET, [this] { handlePluginsPage(); });
  server->on("/plugins-run", HTTP_GET, [this] { handlePluginRunnerPage(); });
  server->on("/api/plugin-jobs", HTTP_POST, [this] { handlePluginJobSubmit(); });
  server->on("/api/plugin-jobs/claim", HTTP_GET, [this] { handlePluginJobClaim(); });
  server->on("/api/plugin-jobs/complete", HTTP_POST, [this] { handlePluginJobComplete(); });
  server->on("/api/plugin-jobs/status", HTTP_GET, [this] { handlePluginJobStatus(); });
  server->on("/api/relay", HTTP_POST, [this] { handleRelay(); });
  server->on("/api/crypto", HTTP_POST, [this] { handleCrypto(); });
  server->on("/api/fetch", HTTP_POST, [this] { handleFetch(); });
  server->on("/api/book-key", HTTP_POST, [this] { handleBookKey(); });
  server->on("/api/plugin-fs", HTTP_POST, [this] { handlePluginFs(); }, [this] { handlePluginFsUpload(); });

  // Wi-Fi credential endpoints
  server->on("/api/wifi", HTTP_GET, [this] { handleGetWifiNetworks(); });
  server->on("/api/wifi", HTTP_POST, [this] { handlePostWifiNetwork(); });
  server->on("/api/wifi/delete", HTTP_POST, [this] { handleDeleteWifiNetwork(); });

  server->onNotFound([this] { handleNotFound(); });
  LOG_DBG("WEB", "[MEM] Free heap after route setup: %d bytes", ESP.getFreeHeap());

  // Collect WebDAV headers and register handler
  // If-None-Match is collected so static pages and plugin files can answer conditional GETs with 304,
  // and Host for the captive-portal check
  const char* collectedHeaders[] = {"Depth",   "Destination",   "Overwrite", "If",    "Lock-Token",
                                    "Timeout", "If-None-Match", "Host",      "Origin"};
  server->collectHeaders(collectedHeaders, 9);
  server->addHandler(new WebDAVHandler());  // Note: WebDAVHandler will be deleted by WebServer when server is stopped
  LOG_DBG("WEB", "WebDAV handler initialized");

  server->begin();

  // Start WebSocket server for fast binary uploads
  LOG_DBG("WEB", "Starting WebSocket server on port %d...", wsPort);
  wsServer.reset(new WebSocketsServer(wsPort));
  wsInstance = const_cast<CrossPointWebServer*>(this);
  wsServer->begin();
  wsServer->onEvent(wsEventCallback);
  LOG_DBG("WEB", "WebSocket server started");

  udpActive = udp.begin(LOCAL_UDP_PORT);
  LOG_DBG("WEB", "Discovery UDP %s on port %d", udpActive ? "enabled" : "failed", LOCAL_UDP_PORT);

  // Do not subscribe the serving task to the task watchdog. Arduino WebServer
  // permits five-second client and ACK waits, which can consume the entire
  // default watchdog window on a weak connection. The interrupt watchdog still
  // catches hard CPU lockups, matching the rest of the application lifecycle.

  running = true;

  LOG_DBG("WEB", "Web server started on port %d", port);
  // Show the correct IP based on network mode
  const String ipAddr = apMode ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
  LOG_DBG("WEB", "Access at http://%s/", ipAddr.c_str());
  LOG_DBG("WEB", "WebSocket at ws://%s:%d/", ipAddr.c_str(), wsPort);
  LOG_DBG("WEB", "[MEM] Free heap after server.begin(): %d bytes", ESP.getFreeHeap());
}

void CrossPointWebServer::suspendTransferServices() {
  // Leave the WebSocket server alone mid-upload; killing it would abort the
  // transfer. The fetch just stalls that upload until it completes.
  if (wsServer && !wsUploadInProgress) {
    wsServer->close();
    wsServer.reset();
  }
  if (udpActive) udp.stop();
  LOG_DBG("WEB", "Transfer services suspended, heap %u, max block %u", (unsigned)ESP.getFreeHeap(),
          (unsigned)ESP.getMaxAllocHeap());
}

void CrossPointWebServer::resumeTransferServices() {
  if (!running) return;
  if (!wsServer) {
    auto* ws = new (std::nothrow) WebSocketsServer(wsPort);
    if (ws) {
      wsServer.reset(ws);
      wsServer->begin();
      wsServer->onEvent(wsEventCallback);
    } else {
      LOG_ERR("WEB", "OOM: WebSocket server restart");
    }
  }
  if (udpActive) udpActive = udp.begin(LOCAL_UDP_PORT);
  LOG_DBG("WEB", "Transfer services resumed, heap %u, max block %u", (unsigned)ESP.getFreeHeap(),
          (unsigned)ESP.getMaxAllocHeap());
}

bool CrossPointWebServer::dropUploadIfCancelled() const {
  if (!uploadCancelCheck || !uploadCancelCheck()) return false;
  // WebServer's next read of the body then fails and it raises UPLOAD_FILE_ABORTED.
  server->client().stop();
  return true;
}

void CrossPointWebServer::abortWsUpload(const char* tag) {
  // Explicit close() required: file-scope global persists beyond function scope
  wsUploadFile.close();
  String filePath = wsUploadPath;
  if (!filePath.endsWith("/")) filePath += "/";
  filePath += wsUploadFileName;
  if (Storage.remove(filePath.c_str())) {
    LOG_DBG(tag, "Deleted incomplete upload: %s", filePath.c_str());
  } else {
    LOG_DBG(tag, "Failed to delete incomplete upload: %s", filePath.c_str());
  }
  wsUploadInProgress = false;
  wsUploadClientNum = 255;
  wsLastProgressSent = 0;
}

void CrossPointWebServer::stop() {
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
  fileChecksum.reset();
  fileChecksumToken[0] = '\0';
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_STAGE) && \
    CROSSPOINT_EXPERIMENTAL_STAGE
  clearSyncStage();
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
  inventory.reset();
#endif
  if (!running || !server) {
    LOG_DBG("WEB", "stop() called but already stopped (running=%d, server=%p)", running, server.get());
    return;
  }

  LOG_DBG("WEB", "STOP INITIATED - setting running=false first");
  running = false;  // Set this FIRST to prevent handleClient from using server

  LOG_DBG("WEB", "[MEM] Free heap before stop: %d bytes", ESP.getFreeHeap());

  // Close any in-progress WebSocket upload and remove partial file
  if (wsUploadInProgress && wsUploadFile) {
    abortWsUpload("WEB");
  }

  // Stop WebSocket server
  if (wsServer) {
    LOG_DBG("WEB", "Stopping WebSocket server...");
    wsServer->close();
    wsServer.reset();
    wsInstance = nullptr;
    LOG_DBG("WEB", "WebSocket server stopped");
  }

  if (udpActive) {
    udp.stop();
    udpActive = false;
  }

  // Brief delay to allow any in-flight handleClient() calls to complete
  delay(20);

  server->stop();
  LOG_DBG("WEB", "[MEM] Free heap after server->stop(): %d bytes", ESP.getFreeHeap());

  // Brief delay before deletion
  delay(10);

  server.reset();
  LOG_DBG("WEB", "Web server stopped and deleted");
  LOG_DBG("WEB", "[MEM] Free heap after delete server: %d bytes", ESP.getFreeHeap());

  // Note: Static upload variables (uploadFileName, uploadPath, uploadError) are declared
  // later in the file and will be cleared when they go out of scope or on next upload
  LOG_DBG("WEB", "[MEM] Free heap final: %d bytes", ESP.getFreeHeap());
}

bool CrossPointWebServer::idleForPluginDelivery() const {
  // All handlers and plugin delivery run on the same main task. Protect
  // multi-request jobs and leave a quiet interval between HTTP exchanges.
  if (!running || !server || server->client().connected() || wsUploadInProgress || upload.file ||
      static_cast<uint32_t>(millis() - lastHttpRequestAt) < 1000)
    return false;
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
  if (fileChecksum && fileChecksum->state() == filechecksum::State::Pending) return false;
#if defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && CROSSPOINT_EXPERIMENTAL_INVENTORY
  if (inventory) return false;
#endif
#endif
  return true;
}

void CrossPointWebServer::handleClient() {
  static unsigned long lastDebugPrint = 0;

  // Check running flag FIRST before accessing server
  if (!running) {
    return;
  }

  // Double-check server pointer is valid
  if (!server) {
    LOG_DBG("WEB", "WARNING: handleClient called with null server!");
    return;
  }

  // Print debug every 10 seconds to confirm handleClient is being called
  if (millis() - lastDebugPrint > 10000) {
    LOG_DBG("WEB", "handleClient active, server running on port %d", port);
    lastDebugPrint = millis();
  }

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
  expireInventory();
#endif
  server->handleClient();
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_STAGE) && \
    CROSSPOINT_EXPERIMENTAL_STAGE
  // The web server consumes a multipart request inside handleClient(). If the
  // connection closes before its POST callback, retain the file but reset RAM.
  if (syncStageAttempted || syncStageRejected) clearSyncStage();
#endif
  // WebServer otherwise keeps the last request's argument strings allocated
  // until another request arrives. They are no longer observable once its
  // handler returns, so release them now instead of retaining a JSON body.
  releaseRequestArguments(server.get());

  // Handle WebSocket events
  if (wsServer) {
    wsServer->loop();
  }
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
  advanceFileChecksum();
#endif

  // Respond to discovery broadcasts
  if (udpActive) {
    int packetSize = udp.parsePacket();
    if (packetSize > 0) {
      char buffer[16];
      int len = udp.read(buffer, sizeof(buffer) - 1);
      if (len > 0) {
        buffer[len] = '\0';
        if (strcmp(buffer, "hello") == 0) {
          String hostname = WiFi.getHostname();
          if (hostname.isEmpty()) {
            hostname = "crosspoint";
          }
          String message = "crosspoint (on " + hostname + ");" + String(wsPort);
          udp.beginPacket(udp.remoteIP(), udp.remotePort());
          udp.write(reinterpret_cast<const uint8_t*>(message.c_str()), message.length());
          udp.endPacket();
        }
      }
    }
  }
}

CrossPointWebServer::WsUploadStatus CrossPointWebServer::getWsUploadStatus() const {
  WsUploadStatus status;
  status.inProgress = wsUploadInProgress;
  status.received = wsUploadReceived;
  status.total = wsUploadSize;
  status.filename = wsUploadFileName.c_str();
  status.lastCompleteName = wsLastCompleteName.c_str();
  status.lastCompleteSize = wsLastCompleteSize;
  status.lastCompleteAt = wsLastCompleteAt;
  return status;
}

static void sendStaticContent(WebServer* server, const char* data, size_t len, const char* etag,
                              const char* contentType) {
  if (strcmp(contentType, "text/html") == 0) {
    // Read by the page header to hide the Plugins link; sent on 304 too, so it
    // stays current on every navigation without an extra request.
    server->sendHeader("Set-Cookie", SETTINGS.pluginsEnabled ? "cpPlugins=1; Path=/; SameSite=Strict"
                                                             : "cpPlugins=0; Path=/; SameSite=Strict");
  }
  // Content is baked into flash at build time, so the ETag is stable for the
  // lifetime of a firmware image. Honor If-None-Match with a 304 so browsers
  // reuse their cache instead of re-downloading on every navigation.
  if (server->header("If-None-Match") == etag) {
    server->sendHeader("ETag", etag);
    server->sendHeader("Cache-Control", "no-cache");
    server->send(304);
    return;
  }
  server->sendHeader("Content-Encoding", "gzip");
  server->sendHeader("ETag", etag);
  // no-cache: the browser may cache, but must revalidate (conditional GET)
  // before reuse — this is what unlocks 304 responses.
  server->sendHeader("Cache-Control", "no-cache");
  server->send_P(200, contentType, data, len);
}

void CrossPointWebServer::handleRoot() const {
  sendStaticContent(server.get(), HomePageHtml, sizeof(HomePageHtml), HomePageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served root page");
}

void CrossPointWebServer::handleJszip() const {
  sendStaticContent(server.get(), jszip_minJs, jszip_minJsCompressedSize, jszip_minJsETag, "application/javascript");
  LOG_DBG("WEB", "Served jszip.min.js");
}

void CrossPointWebServer::handleNotFound() const {
  // CORS preflight: routes are registered per-method, so OPTIONS requests land
  // here. The Access-Control-Allow-* headers are added by enableCORS().
  if (server->method() == HTTP_OPTIONS) {
    server->send(204, "text/plain", "");
    return;
  }

  String message = "404 Not Found\n\n";
  message += "URI: " + server->uri() + "\n";
  server->send(404, "text/plain", message);
}

void CrossPointWebServer::handleStatus() const {
  // Get correct IP based on AP vs STA mode
  const String ipAddr = apMode ? WiFi.softAPIP().toString() : WiFi.localIP().toString();

  JsonDocument doc;
  doc["bookMoveApiVersion"] = 1;
  doc["bookMoveRecoveryPending"] = bookmove::pending();
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
  doc["fileChecksumApiVersion"] = 1;
  doc["bookDeletionApiVersion"] = 1;
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_STAGE) && \
    CROSSPOINT_EXPERIMENTAL_STAGE
  doc["syncExperimentalStageVersion"] = 1;
  doc["syncExperimentalStageInspectVersion"] = 1;
  doc["syncExperimentalRecoveryPreviewVersion"] = 3;
  doc["syncExperimentalPrepareIntentVersion"] = 1;
  doc["syncExperimentalCopyVersion"] = 1;
#if defined(CROSSPOINT_EXPERIMENTAL_PUBLISH) && CROSSPOINT_EXPERIMENTAL_PUBLISH
  if (experimentalPublicationEnabled) {
    doc["syncExperimentalPublicationVersion"] = 1;
    doc["syncExperimentalParentVersion"] = 1;
  }
#endif
#endif
#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO && defined(CROSSPOINT_EXPERIMENTAL_INVENTORY) && \
    CROSSPOINT_EXPERIMENTAL_INVENTORY
  doc["syncIdentityVersion"] = 1;
#endif
  doc["version"] = CROSSPOINT_VERSION;
  doc["firmwareFamily"] = firmwareidentity::FAMILY;
  doc["pluginApi"] = firmwareidentity::PLUGIN_API_VERSION;
  doc["pluginCapabilities"] = firmwareidentity::PLUGIN_CAPABILITIES;
  doc["ip"] = ipAddr;
  doc["mode"] = apMode ? "AP" : "STA";
  doc["rssi"] = apMode ? 0 : WiFi.RSSI();
  doc["freeHeap"] = ESP.getFreeHeap();
  doc["uptime"] = millis() / 1000;
  // ?plugin=<name> adds a stable device ID for that plugin: sha256(secret ||
  // name). Not reversible to any hardware ID, and different per plugin.
  String plugin = server->arg("plugin");
  plugin.toLowerCase();  // FAT folder names ignore case
  uint8_t secret[32];
  if (!plugin.isEmpty() && plugin.length() <= 64 && deviceSecret(secret)) {
    uint8_t input[32 + 64];
    memcpy(input, secret, sizeof(secret));
    memcpy(input + sizeof(secret), plugin.c_str(), plugin.length());
    uint8_t hash[32];
    if (wc_Sha256Hash(input, sizeof(secret) + plugin.length(), hash) == 0) {
      char hex[65];
      for (size_t i = 0; i < sizeof(hash); i++) snprintf(hex + 2 * i, 3, "%02x", hash[i]);
      doc["deviceId"] = hex;
    }
  }
#if FREEINK_DEVICE_X4 || FREEINK_DEVICE_X3
  doc["device"] = gpio.deviceIsX3() ? "X3" : "X4";
#else
  doc["device"] = BoardConfig::ACTIVE.name;
#endif

  char snBuf[33] = {0};
  bool valid = false;
#if !CONFIG_IDF_TARGET_ESP32
  // Classic ESP32's efuse table has no USER_DATA block (C3/S3 only)
  if (esp_efuse_read_field_blob(ESP_EFUSE_USER_DATA, snBuf, 256) == ESP_OK) {
    valid = snBuf[0] != '\0' && snBuf[0] != (char)0xFF;
    for (int i = 0; i < 32 && snBuf[i] != '\0'; i++) {
      if (!std::isprint(static_cast<unsigned char>(snBuf[i]))) {
        valid = false;
        break;
      }
    }
  }
#endif

  if (valid) {
    doc["serial"] = snBuf;
  } else {
    doc["serial"] = "Not found";
  }

  String response;
  serializeJson(doc, response);
  server->send(200, "application/json", response);
}

bool CrossPointWebServer::streamDirectoryEntries(HalFile& directory) const {
  // A FAT component can occupy 765 UTF-8 bytes. Reuse this space for its JSON
  // row once String owns the name. Previously two nested buffers used 1,012 bytes.
  char row[896];
  JsonDocument doc;
  bool seenFirst = false;
  while (auto file = directory.openNextFile()) {
    const auto length = file.getName(row, sizeof(row));
    if (!length || length >= sizeof(row) || !utf8::isValid(reinterpret_cast<const uint8_t*>(row), length)) return false;
    const String name(row);
    if (name.length() != length) return false;
    bool hidden = name == "." || name == ".." || (!SETTINGS.showHiddenFiles && name.startsWith("."));
    for (const auto* item : FsHelpers::HIDDEN_ITEMS) hidden |= name.equals(item);
    const bool isDirectory = file.isDirectory();
    const uint64_t size = isDirectory ? 0 : file.fileSize64();
    if (file.hasError() || !file.close()) return false;

    if (!hidden) {
      doc.clear();
      doc["name"] = name;
      doc["size"] = size;
      doc["isDirectory"] = isDirectory;
      doc["isEpub"] = !isDirectory && isEpubFile(name);
      if (doc.overflowed()) return false;
      const size_t written = serializeJson(doc, row, sizeof(row));
      if (!written || written >= sizeof(row)) return false;
      if (seenFirst) server->sendContent(",");
      server->sendContent(row, written);
      seenFirst = true;
    }
    yield();
    resetTaskWatchdogIfSubscribed();
  }
  return !directory.hasError();
}

bool CrossPointWebServer::isEpubFile(const String& filename) const { return FsHelpers::hasEpubExtension(filename); }

void CrossPointWebServer::handleFileList() const {
  sendStaticContent(server.get(), FilesPageHtml, sizeof(FilesPageHtml), FilesPageHtmlETag, "text/html");
}

void CrossPointWebServer::handleFileListData() const {
  // Get current path from query string (default to root)
  String currentPath = "/";
  if (server->hasArg("path")) {
    currentPath = normalizeWebPath(server->arg("path"));
  }

  auto directory = Storage.openChecked(currentPath.c_str());
  if (!directory) {
    if (Storage.lookupPath(currentPath.c_str()) == HalStorage::PathStatus::Missing)
      server->send(200, "application/json", "[]");
    else
      server->send(503, "text/plain", "Could not read directory");
    return;
  }
  if (!directory.isDirectory()) {
    directory.close();
    server->send(200, "application/json", "[]");
    return;
  }
  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  server->sendContent("[");
  const bool listed = streamDirectoryEntries(directory);
  if (!directory.close() || !listed) {
    // Headers have been sent. A closed, incomplete response tells clients to retry.
    LOG_ERR("WEB", "Could not finish listing directory: %s", currentPath.c_str());
    server->client().stop();
    return;
  }
  server->sendContent("]");
  // End of streamed response, empty chunk to signal client
  server->sendContent("");
  LOG_DBG("WEB", "Served file listing page for path: %s", currentPath.c_str());
}

void CrossPointWebServer::streamFileToClient(HalFile& file) const {
  NetworkClient client = server->client();
  static constexpr size_t CHUNK_SIZE = 4096;
  // Off the stack: the web-server task also runs TLS and SD from this stack.
  auto buffer = makeUniqueNoThrow<uint8_t[]>(CHUNK_SIZE);
  if (!buffer) {
    LOG_ERR("WEB", "OOM: %u byte stream buffer", (unsigned)CHUNK_SIZE);
    return;
  }

  bool ok = true;
  while (ok && file.available()) {
    const int result = file.read(buffer.get(), CHUNK_SIZE);
    if (result <= 0) break;
    const size_t bytesRead = static_cast<size_t>(result);
    size_t totalWritten = 0;
    while (totalWritten < bytesRead) {
      resetTaskWatchdogIfSubscribed();
      const size_t wrote = client.write(buffer.get() + totalWritten, bytesRead - totalWritten);
      if (wrote == 0) {
        ok = false;
        break;
      }
      totalWritten += wrote;
    }
  }
  client.clear();
}

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
void CrossPointWebServer::sendFileChecksum() {
  const char* digest = fileChecksum->digest();
  const auto state = fileChecksum->state();
  int status = 503;
  switch (state) {
    case filechecksum::State::Pending:
      status = 202;
      break;
    case filechecksum::State::Complete:
    case filechecksum::State::Cancelled:
      status = 200;
      break;
    case filechecksum::State::Changed:
    case filechecksum::State::WrongSize:
      status = 409;
      break;
    case filechecksum::State::NotFound:
      status = 404;
      break;
    case filechecksum::State::Invalid:
      status = 400;
      break;
    case filechecksum::State::IoError:
    case filechecksum::State::NoMemory:
    case filechecksum::State::Unavailable:
    case filechecksum::State::HashError:
      break;
  }
  JsonDocument doc;
  doc["state"] = filechecksum::stateName(state);
  doc["token"] = fileChecksumToken;
  doc["path"] = fileChecksum->path();
  doc["size"] = fileChecksum->size();
  doc["processed"] = fileChecksum->processed();
  if (state == filechecksum::State::Complete && digest) doc["sha256"] = digest;
  String response;
  serializeJson(doc, response);
  server->sendHeader("Cache-Control", "no-store");
  server->send(status, "application/json", response);
}

void CrossPointWebServer::advanceFileChecksum() {
  if (!fileChecksum) return;
  if (static_cast<uint32_t>(millis() - fileChecksumLastRequest) >= 60000U) {
    fileChecksum.reset();
    fileChecksumToken[0] = '\0';
    return;
  }
  if (fileChecksum->state() != filechecksum::State::Pending) return;
  if (uploadCancelCheck && uploadCancelCheck()) {
    fileChecksum->cancel();
    return;
  }
  resetTaskWatchdogIfSubscribed();
  fileChecksum->advance();
  resetTaskWatchdogIfSubscribed();
  yield();
}

void CrossPointWebServer::handleFileChecksumStart() {
  if (fileChecksum && static_cast<uint32_t>(millis() - fileChecksumLastRequest) >= 60000U) fileChecksum.reset();
  if ((fileChecksum && fileChecksum->state() == filechecksum::State::Pending) || wsUploadInProgress || upload.file) {
    server->send(409, "application/json", "{\"state\":\"busy\"}");
    return;
  }
  const String raw = server->arg("path");
  const String size = server->arg("size");
  uint64_t expected = 0;
  if (server->args() != 2 || !server->hasArg("path") || !server->hasArg("size") ||
      !filechecksum::validPath({raw.c_str(), raw.length()}) ||
      !filechecksum::parseSize({size.c_str(), size.length()}, expected)) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  const String path = normalizeWebPath(raw);
  if (path != raw) {
    server->send(400, "application/json", "{\"state\":\"invalid\"}");
    return;
  }
  fileChecksum = makeUniqueNoThrow<filechecksum::Job>(Storage, std::string(path.c_str()), expected);
  if (!fileChecksum) {
    server->send(503, "application/json", "{\"state\":\"no_memory\"}");
    return;
  }
  uint8_t token[16];
  esp_fill_random(token, sizeof(token));
  constexpr char HEX_DIGITS[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(token); ++i) {
    fileChecksumToken[i * 2] = HEX_DIGITS[token[i] >> 4];
    fileChecksumToken[i * 2 + 1] = HEX_DIGITS[token[i] & 15];
  }
  fileChecksumToken[32] = '\0';
  fileChecksumLastRequest = millis();
  sendFileChecksum();
}

void CrossPointWebServer::handleFileChecksumStatus() {
  if (!fileChecksum || static_cast<uint32_t>(millis() - fileChecksumLastRequest) >= 60000U || server->args() != 1 ||
      !server->hasArg("token") || server->arg("token").length() != 32 || server->arg("token") != fileChecksumToken) {
    server->send(404, "application/json", "{\"state\":\"not_found\"}");
    return;
  }
  fileChecksumLastRequest = millis();
  sendFileChecksum();
}

void CrossPointWebServer::handleFileChecksumCancel() {
  if (!fileChecksum || static_cast<uint32_t>(millis() - fileChecksumLastRequest) >= 60000U || server->args() != 1 ||
      !server->hasArg("token") || server->arg("token").length() != 32 || server->arg("token") != fileChecksumToken) {
    server->send(404, "application/json", "{\"state\":\"not_found\"}");
    return;
  }
  fileChecksum->cancel();
  fileChecksumLastRequest = millis();
  sendFileChecksum();
}
#endif

void CrossPointWebServer::handleDownload() const {
  if (!server->hasArg("path")) {
    server->send(400, "text/plain", "Missing path");
    return;
  }

  String itemPath = normalizeWebPath(server->arg("path"));
  if (itemPath.isEmpty() || itemPath == "/") {
    server->send(400, "text/plain", "Invalid path");
    return;
  }

  const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);
  if (itemName.startsWith(".") || protectedpaths::isSensitivePath(itemPath.c_str())) {
    server->send(403, "text/plain", "Cannot access system files");
    return;
  }
  for (const auto* item : FsHelpers::HIDDEN_ITEMS) {
    if (itemName.equals(item)) {
      server->send(403, "text/plain", "Cannot access protected items");
      return;
    }
  }

  if (!Storage.exists(itemPath.c_str())) {
    server->send(404, "text/plain", "Item not found");
    return;
  }

  HalFile file = Storage.open(itemPath.c_str());
  if (!file) {
    server->send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    server->send(400, "text/plain", "Path is a directory");
    return;
  }

  String contentType = "application/octet-stream";
  if (isEpubFile(itemPath)) {
    contentType = "application/epub+zip";
  }

  char nameBuf[128] = {0};
  String filename = "download";
  if (file.getName(nameBuf, sizeof(nameBuf))) {
    filename = nameBuf;
  }

  server->setContentLength(file.size());
  server->sendHeader("Content-Disposition", "attachment; filename=\"" + filename + "\"");
  server->send(200, contentType.c_str(), "");
  streamFileToClient(file);
  file.close();
}

// Diagnostic counters for upload performance analysis
static unsigned long uploadStartTime = 0;
static unsigned long totalWriteTime = 0;
static size_t writeCount = 0;

static bool flushUploadBuffer(CrossPointWebServer::UploadState& state) {
  if (state.bufferPos > 0 && state.file) {
    resetTaskWatchdogIfSubscribed();  // Reset watchdog before potentially slow SD write
    const unsigned long writeStart = millis();
    const size_t written = state.file.write(state.buffer.get(), state.bufferPos);
    totalWriteTime += millis() - writeStart;
    writeCount++;
    resetTaskWatchdogIfSubscribed();  // Reset watchdog after SD write

    if (written != state.bufferPos) {
      LOG_DBG("WEB", "[UPLOAD] Buffer flush failed: expected %d, wrote %d", state.bufferPos, written);
      state.bufferPos = 0;
      return false;
    }
    state.bufferPos = 0;
  }
  return true;
}

static String uploadDestPath(const CrossPointWebServer::UploadState& state) {
  String filePath = state.path;
  if (!filePath.endsWith("/")) filePath += "/";
  filePath += state.fileName;
  return filePath;
}

// The path being written: the destination itself, or "<dest>.part" while overwriting.
static String uploadWritePath(const CrossPointWebServer::UploadState& state) {
  return state.staged ? uploadDestPath(state) + ".part" : uploadDestPath(state);
}

static bool openUploadFile(const String& path, const bool replacing, HalFile& file) {
  if (replacing) return Storage.openFileForWrite("WEB", path.c_str(), file);
  struct Context {
    const String& path;
    HalFile& file;
  } context{path, file};
  // A known collision must not attempt a writable open and poison retries.
  // Keep lookup and exclusive creation under the same HAL storage lock.
  return Storage.withStorageLock(
      [](void* raw) {
        auto& c = *static_cast<Context*>(raw);
        if (Storage.lookupPath(c.path.c_str()) != HalStorage::PathStatus::Missing) return false;
        c.file = Storage.openChecked(c.path.c_str(), O_RDWR | O_CREAT | O_EXCL);
        return static_cast<bool>(c.file);
      },
      &context);
}

// Drop a partially written upload so a truncated book never lands in the library.
// An overwritten file is untouched: only its staged copy is removed.
static void removeUploadedFile(const CrossPointWebServer::UploadState& state) {
  Storage.remove(uploadWritePath(state).c_str());
}

void CrossPointWebServer::handleUpload(UploadState& state) const {
  static size_t lastLoggedSize = 0;

  // Reset watchdog at start of every upload callback - HTTP parsing can be slow
  resetTaskWatchdogIfSubscribed();

  // Safety check: ensure server is still valid
  if (!running || !server) {
    LOG_DBG("WEB", "[UPLOAD] ERROR: handleUpload called but server not running!");
    return;
  }

  const HTTPUpload& upload = server->upload();

  if (upload.status == UPLOAD_FILE_START) {
    // Reset watchdog - this is the critical 1% crash point
    resetTaskWatchdogIfSubscribed();

    state.fileName = upload.filename;
    state.size = 0;
    state.success = false;
    state.error = "";
    state.staged = false;
    uploadStartTime = millis();
    lastLoggedSize = 0;
    state.bufferPos = 0;
    totalWriteTime = 0;
    writeCount = 0;
    state.buffer.reset();

    if (!FsHelpers::isSafePathComponent(state.fileName)) {
      state.error = "Invalid file name";
      LOG_DBG("WEB", "[UPLOAD] Rejected unsafe filename: %s", state.fileName.c_str());
      return;
    }

    // Get upload path from query parameter (defaults to root if not specified)
    // Note: We use query parameter instead of form data because multipart form
    // fields aren't available until after file upload completes
    if (server->hasArg("path")) {
      state.path = normalizeWebPath(server->arg("path"));
    } else {
      state.path = "/";
    }

    LOG_DBG("WEB", "[UPLOAD] START: %s to path: %s", state.fileName.c_str(), state.path.c_str());
    LOG_DBG("WEB", "[UPLOAD] Free heap: %d bytes", ESP.getFreeHeap());

    String filePath = state.path;
    if (!filePath.endsWith("/")) filePath += "/";
    filePath += state.fileName;
    if (protectedpaths::isSensitivePath(filePath.c_str(), protectedpaths::PathAccess::Write)) {
      state.error = "Cannot write protected items";
      return;
    }

    // Check if file already exists - SD operations can be slow
    resetTaskWatchdogIfSubscribed();
    if (Storage.exists(filePath.c_str())) {
      const String overwrite = server->arg("overwrite");
      if (overwrite != "1" && overwrite != "true") {
        state.error = "File already exists: " + state.fileName;
        LOG_DBG("WEB", "[UPLOAD] Collision: %s", filePath.c_str());
        return;
      }
      HalFile existing = Storage.open(filePath.c_str());
      if (existing && existing.isDirectory()) {
        state.error = "A folder with this name already exists: " + state.fileName;
        LOG_DBG("WEB", "[UPLOAD] Folder collision: %s", filePath.c_str());
        return;
      }
      existing.close();
      state.staged = true;
    }

    // The buffer spans upload callbacks; keep it off the task stack and release it at the end.
    state.buffer = makeUniqueNoThrow<uint8_t[]>(UploadState::UPLOAD_BUFFER_SIZE);
    if (!state.buffer) {
      state.error = tr(STR_MEMORY_ERROR);
      LOG_ERR("WEB", "OOM: upload buffer");
      return;
    }

    // Open file for writing - this can be slow due to FAT cluster allocation
    resetTaskWatchdogIfSubscribed();
    if (!openUploadFile(uploadWritePath(state), state.staged, state.file)) {
      state.error = "Failed to create file on SD card";
      LOG_DBG("WEB", "[UPLOAD] FAILED to create file: %s", uploadWritePath(state).c_str());
      state.buffer.reset();
      return;
    }
    resetTaskWatchdogIfSubscribed();

    LOG_DBG("WEB", "[UPLOAD] File created successfully: %s", uploadWritePath(state).c_str());
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (dropUploadIfCancelled()) return;
    if (state.file && state.error.isEmpty()) {
      // Buffer incoming data and flush when buffer is full
      // This reduces SD card write operations and improves throughput
      const uint8_t* data = upload.buf;
      size_t remaining = upload.currentSize;

      while (remaining > 0) {
        const size_t space = UploadState::UPLOAD_BUFFER_SIZE - state.bufferPos;
        const size_t toCopy = (remaining < space) ? remaining : space;

        memcpy(state.buffer.get() + state.bufferPos, data, toCopy);
        state.bufferPos += toCopy;
        data += toCopy;
        remaining -= toCopy;

        // Flush buffer when full
        if (state.bufferPos >= UploadState::UPLOAD_BUFFER_SIZE) {
          if (!flushUploadBuffer(state)) {
            state.error = "Failed to write to SD card - disk may be full";
            state.file.close();
            state.buffer.reset();
            removeUploadedFile(state);
            return;
          }
        }
      }

      state.size += upload.currentSize;

      // Log progress every 100KB
      if (state.size - lastLoggedSize >= 102400) {
        const unsigned long elapsed = millis() - uploadStartTime;
        const float kbps = (elapsed > 0) ? (state.size / 1024.0) / (elapsed / 1000.0) : 0;
        LOG_DBG("WEB", "[UPLOAD] %d bytes (%.1f KB), %.1f KB/s, %d writes", state.size, state.size / 1024.0, kbps,
                writeCount);
        lastLoggedSize = state.size;
      }
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!server->client().connected()) return;
    if (state.file) {
      // Flush any remaining buffered data
      if (!flushUploadBuffer(state)) {
        state.error = "Failed to write final data to SD card";
      }
      // close() writes the final size: a failed close must not replace the original.
      if (!state.file.close() && state.error.isEmpty()) state.error = "Failed to write final data to SD card";
      bool keepStaged = false;
      if (state.error.isEmpty() && state.staged) {
        resetTaskWatchdogIfSubscribed();  // removing a large original walks its cluster chain
        const String dest = uploadDestPath(state);
        if (!Storage.replaceFile(uploadWritePath(state).c_str(), dest.c_str())) {
          LOG_ERR("WEB", "[UPLOAD] Replace failed: %s", dest.c_str());
          // replaceFile removes the original before the rename: if it is gone,
          // the staged copy is the only one left, so keep it.
          keepStaged = !Storage.exists(dest.c_str());
          state.error = keepStaged ? "Replace failed; the new file is kept as " + state.fileName + ".part"
                                   : "Failed to replace the existing file";
          if (keepStaged) {
            // The original is gone: drop its cache and Library entry.
            if (!clearUploadedBookCache(dest.c_str())) LOG_ERR("WEB", "Could not refresh EPUB cache");
            if (library::isLibraryBookFile(dest.c_str())) library::markLibraryIndexDirty();
          }
        }
      }
      if (!state.error.isEmpty() && !keepStaged) removeUploadedFile(state);

      if (state.error.isEmpty()) {
        state.success = true;
        const unsigned long elapsed = millis() - uploadStartTime;
        const float avgKbps = (elapsed > 0) ? (state.size / 1024.0) / (elapsed / 1000.0) : 0;
        const float writePercent = (elapsed > 0) ? (totalWriteTime * 100.0 / elapsed) : 0;
        LOG_DBG("WEB", "[UPLOAD] Complete: %s (%d bytes in %lu ms, avg %.1f KB/s)", state.fileName.c_str(), state.size,
                elapsed, avgKbps);
        LOG_DBG("WEB", "[UPLOAD] Diagnostics: %d writes, total write time: %lu ms (%.1f%%)", writeCount, totalWriteTime,
                writePercent);

        // Clear epub cache after uploading the file
        String filePath = state.path;
        if (!filePath.endsWith("/")) filePath += "/";
        filePath += state.fileName;
        if (!clearUploadedBookCache(filePath.c_str())) {
          state.success = false;
          state.error = "File saved, but the EPUB cache could not be refreshed";
        }
        if (library::isLibraryBookFile(filePath.c_str())) library::markLibraryIndexDirty();
      }
    }
    state.buffer.reset();
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    state.bufferPos = 0;  // Discard buffered data
    state.buffer.reset();
    if (state.file) {
      state.file.close();
      removeUploadedFile(state);
    }
    state.error = "Upload aborted";
    LOG_DBG("WEB", "Upload aborted");
  }
}

void CrossPointWebServer::handleUploadPost(UploadState& state) const {
  if (state.success) {
    server->send(200, "text/plain", "File uploaded successfully: " + state.fileName);
  } else {
    const String error = state.error.isEmpty() ? "Unknown error during upload" : state.error;
    server->send(400, "text/plain", error);
  }
}

void CrossPointWebServer::handleCreateFolder() const {
  // Get folder name from form data
  if (!server->hasArg("name")) {
    server->send(400, "text/plain", "Missing folder name");
    return;
  }

  const String folderName = server->arg("name");

  // Validate folder name
  if (folderName.isEmpty()) {
    server->send(400, "text/plain", "Folder name cannot be empty");
    return;
  }
  if (!FsHelpers::isSafePathComponent(folderName)) {
    LOG_DBG("WEB", "Rejected unsafe folder name: %s", folderName.c_str());
    server->send(400, "text/plain", "Invalid folder name");
    return;
  }
  if (isProtectedItemName(folderName)) {
    LOG_DBG("WEB", "Rejected protected folder name: %s", folderName.c_str());
    server->send(403, "text/plain", "Cannot create protected item");
    return;
  }

  // Get parent path
  String parentPath = "/";
  if (server->hasArg("path")) {
    parentPath = normalizeWebPath(server->arg("path"));
  }

  // Build full folder path
  String folderPath = parentPath;
  if (!folderPath.endsWith("/")) folderPath += "/";
  folderPath += folderName;

  if (protectedpaths::isSensitivePath(folderPath.c_str(), protectedpaths::PathAccess::Write)) {
    server->send(403, "text/plain", "Cannot create protected item");
    return;
  }

  LOG_DBG("WEB", "Creating folder: %s", folderPath.c_str());

  // Check if already exists
  if (Storage.exists(folderPath.c_str())) {
    server->send(400, "text/plain", "Folder already exists");
    return;
  }

  // Create the folder
  if (Storage.mkdir(folderPath.c_str())) {
    LOG_DBG("WEB", "Folder created successfully: %s", folderPath.c_str());
    server->send(200, "text/plain", "Folder created: " + folderName);
  } else {
    LOG_DBG("WEB", "Failed to create folder: %s", folderPath.c_str());
    server->send(500, "text/plain", "Failed to create folder");
  }
}

void CrossPointWebServer::handleRename() const {
  if (!server->hasArg("path") || !server->hasArg("name")) {
    server->send(400, "text/plain", "Missing path or new name");
    return;
  }

  String itemPath = normalizeWebPath(server->arg("path"));
  String newName = server->arg("name");
  newName.trim();

  if (itemPath.isEmpty() || itemPath == "/") {
    server->send(400, "text/plain", "Invalid path");
    return;
  }
  if (newName.isEmpty()) {
    server->send(400, "text/plain", "New name cannot be empty");
    return;
  }
  if (newName.indexOf('/') >= 0 || newName.indexOf('\\') >= 0) {
    server->send(400, "text/plain", "Invalid file name");
    return;
  }
  if (isProtectedItemName(newName)) {
    server->send(403, "text/plain", "Cannot rename to protected name");
    return;
  }

  const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);
  if (isProtectedItemName(itemName)) {
    server->send(403, "text/plain", "Cannot rename protected item");
    return;
  }
  if (newName == itemName) {
    server->send(200, "text/plain", "Name unchanged");
    return;
  }

  if (!Storage.exists(itemPath.c_str())) {
    server->send(404, "text/plain", "Item not found");
    return;
  }

  HalFile file = Storage.open(itemPath.c_str());
  if (!file) {
    server->send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    server->send(400, "text/plain", "Only files can be renamed");
    return;
  }

  String parentPath = itemPath.substring(0, itemPath.lastIndexOf('/'));
  if (parentPath.isEmpty()) {
    parentPath = "/";
  }
  String newPath = parentPath;
  if (!newPath.endsWith("/")) {
    newPath += "/";
  }
  newPath += newName;
  if (protectedpaths::isSensitivePath(itemPath.c_str(), protectedpaths::PathAccess::Remove) ||
      protectedpaths::isSensitivePath(newPath.c_str(), protectedpaths::PathAccess::Write)) {
    file.close();
    server->send(403, "text/plain", "Cannot move protected item");
    return;
  }

  if (Storage.exists(newPath.c_str())) {
    file.close();
    server->send(409, "text/plain", "Target already exists");
    return;
  }

  file.close();
  if (bookmove::managedBook(itemPath.c_str())) {
    if (wsUploadInProgress || upload.file) {
      bookmove::sendResult(*server, bookmove::Result::Busy);
      return;
    }
    bookmove::sendResult(*server, bookmove::move(itemPath.c_str(), newPath.c_str()));
    return;
  }
  const bool success = ClippingStore::moveBook(itemPath.c_str(), newPath.c_str());

  if (success) {
    LOG_DBG("WEB", "Renamed file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(200, "text/plain", "Renamed successfully");
  } else {
    LOG_ERR("WEB", "Failed to rename file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(500, "text/plain", "Failed to rename file");
  }
}

void CrossPointWebServer::handleMove() const {
  if (!server->hasArg("path") || !server->hasArg("dest")) {
    server->send(400, "text/plain", "Missing path or destination");
    return;
  }

  String itemPath = normalizeWebPath(server->arg("path"));
  String destPath = normalizeWebPath(server->arg("dest"));

  if (itemPath.isEmpty() || itemPath == "/") {
    server->send(400, "text/plain", "Invalid path");
    return;
  }
  if (destPath.isEmpty()) {
    server->send(400, "text/plain", "Invalid destination");
    return;
  }

  const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);
  if (isProtectedItemName(itemName)) {
    server->send(403, "text/plain", "Cannot move protected item");
    return;
  }
  if (destPath != "/") {
    const String destName = destPath.substring(destPath.lastIndexOf('/') + 1);
    if (isProtectedItemName(destName)) {
      server->send(403, "text/plain", "Cannot move into protected folder");
      return;
    }
  }

  if (!Storage.exists(itemPath.c_str())) {
    server->send(404, "text/plain", "Item not found");
    return;
  }

  HalFile file = Storage.open(itemPath.c_str());
  if (!file) {
    server->send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    server->send(400, "text/plain", "Only files can be moved");
    return;
  }

  if (!Storage.exists(destPath.c_str())) {
    file.close();
    server->send(404, "text/plain", "Destination not found");
    return;
  }
  HalFile destDir = Storage.open(destPath.c_str());
  if (!destDir || !destDir.isDirectory()) {
    if (destDir) {
      destDir.close();
    }
    file.close();
    server->send(400, "text/plain", "Destination is not a folder");
    return;
  }
  destDir.close();

  String newPath = destPath;
  if (!newPath.endsWith("/")) {
    newPath += "/";
  }
  newPath += itemName;
  if (protectedpaths::isSensitivePath(itemPath.c_str(), protectedpaths::PathAccess::Remove) ||
      protectedpaths::isSensitivePath(newPath.c_str(), protectedpaths::PathAccess::Write)) {
    file.close();
    server->send(403, "text/plain", "Cannot move protected item");
    return;
  }

  if (newPath == itemPath) {
    file.close();
    server->send(200, "text/plain", "Already in destination");
    return;
  }
  if (Storage.exists(newPath.c_str())) {
    file.close();
    server->send(409, "text/plain", "Target already exists");
    return;
  }

  file.close();
  if (bookmove::managedBook(itemPath.c_str())) {
    if (wsUploadInProgress || upload.file) {
      bookmove::sendResult(*server, bookmove::Result::Busy);
      return;
    }
    bookmove::sendResult(*server, bookmove::move(itemPath.c_str(), newPath.c_str()));
    return;
  }
  const bool success = ClippingStore::moveBook(itemPath.c_str(), newPath.c_str());

  if (success) {
    LOG_DBG("WEB", "Moved file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(200, "text/plain", "Moved successfully");
  } else {
    LOG_ERR("WEB", "Failed to move file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(500, "text/plain", "Failed to move file");
  }
}

void CrossPointWebServer::handleDelete() const {
  // To ensure backwards compatibility, plain `path` is mapped
  // to a single element JSON array.
  bool hasPathArg = server->hasArg("path");
  bool hasPathsArg = server->hasArg("paths");
  // Check 'paths' or `path` argument is provided
  if (!(hasPathArg || hasPathsArg)) {
    server->send(400, "text/plain", "Missing `path` or `paths` argument");
    return;
  }
  if (hasPathArg && hasPathsArg) {
    server->send(400, "text/plain", "Provide either 'path' or 'paths', not both");
    return;
  }

  // Parse paths
  String pathsArg;
  JsonDocument doc;
  DeserializationError error = DeserializationError(DeserializationError::Code::Ok);
  if (hasPathsArg) {
    pathsArg = server->arg("paths");
    error = deserializeJson(doc, pathsArg);
  } else {
    pathsArg = server->arg("path");
    doc.add(pathsArg);
  }
  if (error) {
    server->send(400, "text/plain", "Invalid paths format");
    return;
  }

  auto paths = doc.as<JsonArray>();
  if (paths.isNull() || paths.size() == 0) {
    server->send(400, "text/plain", "No paths provided");
    return;
  }

  // Iterate over paths and delete each item
  bool allSuccess = true;
  int failureStatus = 500;
  String failedItems;

  for (const auto& p : paths) {
    auto itemPath = normalizeWebPath(p.as<String>());

    // Validate path
    if (itemPath.isEmpty() || itemPath == "/") {
      failedItems += itemPath + " (cannot delete root); ";
      allSuccess = false;
      continue;
    }

    // Security check: prevent deletion of protected items
    const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);

    // Credential stores are protected. Hidden (dot-named) items can be deleted.
    if (protectedpaths::isSensitivePath(itemPath.c_str(), protectedpaths::PathAccess::Remove)) {
      failedItems += itemPath + " (protected file); ";
      allSuccess = false;
      continue;
    }

    // Check against explicitly protected items
    bool isProtected = false;
    for (const auto* item : FsHelpers::HIDDEN_ITEMS) {
      if (itemName.equals(item)) {
        isProtected = true;
        break;
      }
    }
    if (isProtected) {
      failedItems += itemPath + " (protected file); ";
      allSuccess = false;
      continue;
    }

    // Check if item exists
    if (!Storage.exists(itemPath.c_str())) {
      failedItems += itemPath + " (not found); ";
      allSuccess = false;
      continue;
    }

    // Decide whether it's a directory or file by opening it
    bool success = false;
    auto issue = BookDeleteIssue::None;
    HalFile f = Storage.open(itemPath.c_str());
    if (f && f.isDirectory()) {
      // For folders, ensure empty before removing
      HalFile entry = f.openNextFile();
      if (entry) {
        entry.close();
        f.close();
        failedItems += itemPath + " (folder not empty); ";
        allSuccess = false;
        continue;
      }
      f.close();
      success = Storage.rmdir(itemPath.c_str());
    } else {
      // It's a file (or couldn't open as dir) — remove file
      if (f) f.close();
      success = removeBookFileWithReceipt(itemPath.c_str(), &issue);
    }

    if (!success) {
      if (const char* message = bookDeleteIssueMessage(issue)) {
        if (issue == BookDeleteIssue::InsufficientSpace)
          failureStatus = 507;
        else if (failureStatus == 500)
          failureStatus = 422;
        failedItems += itemPath + " (" + message + "); ";
      } else {
        failedItems += itemPath + " (deletion failed); ";
      }
      allSuccess = false;
    }
  }

  if (allSuccess) {
    server->send(200, "text/plain", "All items deleted successfully");
  } else {
    server->send(failureStatus, "text/plain", "Failed to delete some items: " + failedItems);
  }
}

void CrossPointWebServer::handleSettingsPage() const {
  sendStaticContent(server.get(), SettingsPageHtml, sizeof(SettingsPageHtml), SettingsPageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served settings page");
}

void CrossPointWebServer::handleGetReaderBars() const {
  JsonDocument doc;
  readerbareditor::writeLayout(doc["layout"].to<JsonObject>(), readerbareditor::snapshot(SETTINGS));
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_TIME)
  doc["chapterTime"] = true;
#else
  doc["chapterTime"] = false;
#endif
  doc["clockAvailable"] = halClock.isAvailable();
  char date[32];
  formatDisplayDate(date, sizeof(date));
  doc["datePreview"] = date;
  doc["showBatteryPercent"] = SETTINGS.hideBatteryPercentage == CrossPointSettings::HIDE_NEVER;
  auto labels = doc["labels"].to<JsonObject>();
  using namespace readerbarlabels;
  const auto list = [&](const char* key, const auto& ids) {
    auto options = labels[key].to<JsonArray>();
    for (auto id : ids) options.add(I18N.get(id));
  };
  list("slots", SLOT_LABELS);
  list("items", ITEM_LABELS);
  list("progress", PROGRESS_LABELS);
  list("thickness", THICKNESS_LABELS);
  list("decimals", DECIMAL_LABELS);
  list("batteryStyle", BATTERY_LABELS);
  list("sizes", SIZE_LABELS);
  labels["display"] = tr(STR_HOME_MENU_BAR);
  labels["displayEnabled"] = tr(STR_USE_HOME_MENU_BAR);
  labels["displayLeft"] = tr(STR_HOME_BAR_LEFT);
  labels["displayRight"] = tr(STR_HOME_BAR_RIGHT);
  labels["textSize"] = tr(STR_STATUS_BAR_TEXT_SIZE);
  labels["top"] = tr(STR_BAR_TOP);
  labels["bottom"] = tr(STR_BAR_BOTTOM);
  labels["enabled"] = tr(STR_BAR_USE_CUSTOM);
  labels["hidden"] = tr(STR_BAR_HIDDEN);
  labels["centered"] = tr(STR_BAR_CENTERED);
  labels["separator"] = tr(STR_BAR_SEPARATOR);
  labels["progressName"] = tr(STR_PROGRESS_BAR);
  labels["thicknessName"] = tr(STR_PROGRESS_BAR_THICKNESS);
  labels["decimalsName"] = tr(STR_BAR_PERCENT_FORMAT);
  labels["batteryStyleName"] = tr(STR_BAR_BATTERY_STYLE);
  String output;
  const auto bytes = measureJson(doc);
  if (doc.overflowed() || !output.reserve(bytes) || serializeJson(doc, output) != bytes) {
    server->send(503, "text/plain", "Reader bar settings unavailable");
    return;
  }
  server->sendHeader("Cache-Control", "no-store");
  server->send(200, "application/json", output);
}

void CrossPointWebServer::handlePostReaderBars() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing layout");
    return;
  }
  if (server->clientContentLength() > 2048) {
    server->send(413, "text/plain", "Layout too large");
    return;
  }
  const String body = server->arg("plain");
  if (body.length() > 2048) {
    server->send(413, "text/plain", "Layout too large");
    return;
  }
  JsonDocument request;
  const auto error = deserializeJson(request, body, DeserializationOption::NestingLimit(5));
  if (error) {
    server->send(error == DeserializationError::NoMemory ? 503 : 400, "text/plain", "Unable to read layout");
    return;
  }
  using readerbareditor::SaveResult;
  switch (readerbareditor::apply(SETTINGS, request.as<JsonVariantConst>())) {
    case SaveResult::Invalid:
      server->send(400, "text/plain", "Invalid layout");
      break;
    case SaveResult::Busy:
      server->send(503, "text/plain", "Reader bar settings unavailable");
      break;
    case SaveResult::Stale:
      server->send(409, "text/plain", "Reader bars changed. Reload before saving.");
      break;
    case SaveResult::Failed:
      server->send(500, "text/plain", tr(STR_WEB_SETTINGS_SAVE_UNCERTAIN));
      break;
    case SaveResult::Unchanged:
    case SaveResult::Saved:
      server->send(200, "text/plain", "OK");
      break;
  }
}

void CrossPointWebServer::handleGetSettings() const {
  if (!const_cast<SdCardFontSystem&>(sdFontSystem).refreshIfDirty()) {
    server->send(503, "application/json", "{\"error\":\"Font list unavailable; retry.\"}");
    return;
  }
  // Pass the SD font registry so the fontFamily setting's enumStringValues
  // includes SD-resident families — otherwise the web API only exposes the
  // three built-in fonts.
  std::vector<DictionaryEntry> dictionaries;
  DictionaryRegistry::discover(dictionaries);
  const auto& settings = getSettingsList(&sdFontSystem.registry(), &dictionaries);

  // Keep the preset row for existing clients. The bundled page requests percentages.
  const bool percentLineHeight = server->hasArg("lineHeight") && server->arg("lineHeight") == "percent";
  // Encode UTF-8 bytes so translated text is safe in an HTTP header.
  String reloadHelp;
  for (const auto* p = reinterpret_cast<const unsigned char*>(tr(STR_WEB_SETTINGS_RELOAD_HELP)); *p; ++p) {
    char encoded[4];
    snprintf(encoded, sizeof(encoded), "%%%02X", static_cast<unsigned>(*p));
    reloadHelp += encoded;
  }
  server->sendHeader("X-Settings-Reload-Help", reloadHelp);
  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  server->sendContent("[");

  char output[512];
  constexpr size_t outputSize = sizeof(output);
  bool seenFirst = false;
  JsonDocument doc;

  for (const auto& s : settings) {
    if (!s.key || s.webHidden) continue;  // Skip ACTION-only entries

    doc.clear();
    doc["key"] = s.key;
    doc["name"] = I18N.get(s.nameId);
    doc["category"] = I18N.get(s.category);

    switch (s.type) {
      case SettingType::TOGGLE: {
        doc["type"] = "toggle";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        }
        break;
      }
      case SettingType::ENUM: {
        const auto labels = s.enumLabels();
        const bool toggle = s.enumStringValues.empty() && labels.size() == 2 && labels[0] == StrId::STR_STATE_OFF &&
                            labels[1] == StrId::STR_STATE_ON;
        doc["type"] = toggle ? "toggle" : "enum";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        } else if (s.valueGetter) {
          doc["value"] = static_cast<int>(s.valueGetter());
        }
        if (toggle) break;
        JsonArray options = doc["options"].to<JsonArray>();
        if (!s.enumStringValues.empty()) {
          for (const auto& opt : s.enumStringValues) {
            options.add(opt);
          }
        } else {
          for (const auto& opt : s.enumLabels()) {
            options.add(I18N.get(opt));
          }
        }
        break;
      }
      case SettingType::VALUE: {
        if (s.valuePtr == &CrossPointSettings::lineHeightPercent) {
          if (!percentLineHeight) {
            static constexpr StrId labels[] = {StrId::STR_SPACING_0_PERCENT,
                                               StrId::STR_SPACING_PLUS_10_PERCENT,
                                               StrId::STR_SPACING_PLUS_20_PERCENT_DEFAULT,
                                               StrId::STR_SPACING_PLUS_30_PERCENT,
                                               StrId::STR_SPACING_PLUS_45_PERCENT,
                                               StrId::STR_SPACING_PLUS_60_PERCENT,
                                               StrId::STR_SPACING_PLUS_75_PERCENT};
            static_assert(std::size(labels) == sizeof(readerlinespacing::PRESET_PERCENTAGES));
            doc["key"] = "lineHeight";
            doc["type"] = "enum";
            doc["value"] = readerlinespacing::nearestPreset(SETTINGS.lineHeightPercent);
            JsonArray options = doc["options"].to<JsonArray>();
            for (const auto label : labels) options.add(I18N.get(label));
            break;
          }
          doc["name"] = tr(STR_LINE_SPACING_PERCENT);
        }
        doc["type"] = "value";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        }
        doc["min"] = s.valueRange.min;
        doc["max"] = s.valueRange.max;
        doc["step"] = s.valueRange.step;
        break;
      }
      case SettingType::STRING: {
        doc["type"] = "string";
        if (s.obfuscated) {
          // Device-bound credentials may contain invalid text after an SD card move.
          doc["value"] = nullptr;
          doc["hasPassword"] =
              s.stringGetter
                  ? !s.stringGetter().empty()
                  : s.stringMaxLen > 0 && *(reinterpret_cast<const char*>(&SETTINGS) + s.stringOffset) != '\0';
        } else if (s.stringGetter) {
          doc["value"] = s.stringGetter();
        } else if (s.stringMaxLen > 0) {
          doc["value"] = reinterpret_cast<const char*>(&SETTINGS) + s.stringOffset;
        }
        break;
      }
      default:
        continue;
    }

    const char* json = output;
    // Only entries over the stack buffer use the heap, e.g. fontFamily with many SD families.
    std::unique_ptr<char[]> large;
    size_t len = serializeJson(doc, output, outputSize);
    if (len >= outputSize) {
      len = measureJson(doc);
      large.reset(new (std::nothrow) char[len + 1]);
      if (!large) {
        LOG_ERR("WEB", "OOM: setting JSON for %s (%zu bytes)", s.key, len);
        continue;
      }
      serializeJson(doc, large.get(), len + 1);
      json = large.get();
    }

    if (seenFirst) {
      server->sendContent(",");
    } else {
      seenFirst = true;
    }
    server->sendContent(json, len);
    yield();                          // Yield to allow WiFi and other tasks to process during a slow send
    resetTaskWatchdogIfSubscribed();  // Reset watchdog: each sendContent() is a blocking network write
  }

  server->sendContent("]");
  server->sendContent("");
  LOG_DBG("WEB", "Served settings API");
}

void CrossPointWebServer::handlePostSettings() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return;
  }

  const String body = server->arg("plain");
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return;
  }

  if (!sdFontSystem.refreshIfDirty()) {
    server->send(503, "application/json", "{\"error\":\"Font list unavailable; retry.\"}");
    return;
  }
  std::vector<DictionaryEntry> dictionaries;
  DictionaryRegistry::discover(dictionaries);
  const auto& settings = getSettingsList(&sdFontSystem.registry(), &dictionaries);
  const auto quickBindingsBefore = readerquickactions::bindingValues(SETTINGS);
  int applied = 0;

  const auto legacyHeight = doc["lineHeight"];
  if (doc["lineHeightPercent"].isNull() && legacyHeight.is<uint8_t>() &&
      legacyHeight.as<uint8_t>() < sizeof(readerlinespacing::PRESET_PERCENTAGES)) {
    SETTINGS.lineHeightPercent = readerlinespacing::fromPreset(legacyHeight.as<uint8_t>());
    ++applied;
  }

  // Older clients set one margin. Explicit axis keys take precedence.
  const auto legacyMargin = doc["screenMargin"];
  if (legacyMargin.is<int>() && legacyMargin.as<int>() >= CrossPointSettings::SCREEN_MARGIN_MIN &&
      legacyMargin.as<int>() <= CrossPointSettings::SCREEN_MARGIN_MAX) {
    if (doc["screenMarginHorizontal"].isNull()) SETTINGS.screenMargin = legacyMargin.as<uint8_t>();
    if (doc["screenMarginVertical"].isNull()) SETTINGS.screenMarginVertical = legacyMargin.as<uint8_t>();
    ++applied;
  }

  for (const auto& s : settings) {
    if (!s.key || s.webHidden) continue;
    if (!doc[s.key].is<JsonVariant>()) continue;

    switch (s.type) {
      case SettingType::TOGGLE: {
        const int val = doc[s.key].as<int>() ? 1 : 0;
        if (s.valuePtr) {
          SETTINGS.*(s.valuePtr) = val;
        }
        applied++;
        break;
      }
      case SettingType::ENUM: {
        const int val = doc[s.key].as<int>();
        const int maxVal = s.enumStringValues.empty() ? static_cast<int>(s.enumLabels().size())
                                                      : static_cast<int>(s.enumStringValues.size());
        if (val >= 0 && val < maxVal) {
          if (s.valuePtr) {
            SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
          } else if (s.valueSetter) {
            s.valueSetter(static_cast<uint8_t>(val));
          }
          applied++;
        }
        break;
      }
      case SettingType::VALUE: {
        const int val = doc[s.key].as<int>();
        if (val >= s.valueRange.min && val <= s.valueRange.max) {
          if (s.valuePtr) {
            SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
          }
          applied++;
        }
        break;
      }
      case SettingType::STRING: {
        const std::string val = doc[s.key].as<std::string>();
        if (s.stringSetter) {
          s.stringSetter(val);
        } else if (s.stringMaxLen > 0) {
          char* ptr = reinterpret_cast<char*>(&SETTINGS) + s.stringOffset;
          strncpy(ptr, val.c_str(), s.stringMaxLen - 1);
          ptr[s.stringMaxLen - 1] = '\0';
        }
        applied++;
        break;
      }
      default:
        break;
    }
  }

  readerquickactions::normalizeChangedBindings(SETTINGS, quickBindingsBefore);
  if (!SETTINGS.saveToFile()) {
    server->send(500, "text/plain", tr(STR_WEB_SETTINGS_SAVE_UNCERTAIN));
    return;
  }

  LOG_DBG("WEB", "Applied %d setting(s)", applied);
  server->send(200, "text/plain", String("Applied ") + String(applied) + " setting(s)");
}

// ---- OPDS Server API ----

void CrossPointWebServer::handleGetOpdsServers() const {
  const auto& servers = OPDS_STORE.getServers();

  // Stream JSON array incrementally to avoid allocating the full response in memory
  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  server->sendContent("[");

  char output[512];
  constexpr size_t outputSize = sizeof(output);
  JsonDocument doc;

  for (size_t i = 0; i < servers.size(); i++) {
    doc.clear();
    doc["index"] = i;
    doc["name"] = servers[i].name;
    doc["url"] = servers[i].url;
    doc["username"] = servers[i].username;
    // Never expose passwords over the API — only indicate whether one is set
    doc["hasPassword"] = !servers[i].password.empty();
    // Header values may hold secrets (e.g. an auth proxy token) — same treatment as passwords
    JsonArray headersArr = doc["headers"].to<JsonArray>();
    for (const auto& header : servers[i].customHeaders) {
      JsonObject h = headersArr.add<JsonObject>();
      h["name"] = header.name;
      h["hasValue"] = !header.value.empty();
    }

    const size_t written = serializeJson(doc, output, outputSize);
    if (written >= outputSize) continue;

    if (i > 0) server->sendContent(",");
    server->sendContent(output);
    yield();                          // Yield to allow WiFi and other tasks to process during a slow send
    resetTaskWatchdogIfSubscribed();  // Reset watchdog: each sendContent() is a blocking network write
  }

  server->sendContent("]");
  server->sendContent("");
  LOG_DBG("WEB", "Served OPDS servers API (%zu servers)", servers.size());
}

void CrossPointWebServer::handlePostOpdsServer() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return;
  }

  const String body = server->arg("plain");
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return;
  }

  OpdsServer opdsServer;
  opdsServer.name = doc["name"] | std::string("");
  opdsServer.url = doc["url"] | std::string("");
  opdsServer.username = doc["username"] | std::string("");

  // The password field is optional in the JSON payload. When absent (vs. present but empty),
  // we preserve the existing password — the web UI omits it when the user hasn't changed it.
  bool hasPasswordField = doc["password"].is<const char*>() || doc["password"].is<std::string>();
  std::string password = doc["password"] | std::string("");

  // Custom headers: the "headers" array is optional and, when present, is expected to have
  // one entry per slot. Each entry's "value" key is optional the same way "password" is above
  // — absent means preserve that slot's existing value on update.
  bool hasHeadersField = doc["headers"].is<JsonArrayConst>();
  std::array<std::string, OpdsServer::MAX_CUSTOM_HEADERS> headerNames;
  std::array<bool, OpdsServer::MAX_CUSTOM_HEADERS> headerValueProvided{};
  std::array<std::string, OpdsServer::MAX_CUSTOM_HEADERS> headerValues;
  if (hasHeadersField) {
    size_t i = 0;
    for (JsonObjectConst h : doc["headers"].as<JsonArrayConst>()) {
      if (i >= OpdsServer::MAX_CUSTOM_HEADERS) break;
      headerNames[i] = h["name"] | std::string("");
      headerValueProvided[i] = h["value"].is<const char*>() || h["value"].is<std::string>();
      headerValues[i] = h["value"] | std::string("");
      i++;
    }
  }

  if (doc["index"].is<int>()) {
    int idx = doc["index"].as<int>();
    if (idx < 0 || idx >= static_cast<int>(OPDS_STORE.getCount())) {
      server->send(400, "text/plain", "Invalid server index");
      return;
    }
    const auto* existing = OPDS_STORE.getServer(static_cast<size_t>(idx));
    // Preserve existing password if not explicitly provided
    if (!hasPasswordField && existing) password = existing->password;
    opdsServer.password = password;

    for (size_t i = 0; i < OpdsServer::MAX_CUSTOM_HEADERS; i++) {
      if (hasHeadersField) {
        opdsServer.customHeaders[i].name = headerNames[i];
        if (headerNames[i].empty()) {
          // An empty name clears the slot outright — never leave a stale value
          // paired with no name, even if the payload omitted "value".
          opdsServer.customHeaders[i].value.clear();
        } else {
          opdsServer.customHeaders[i].value =
              headerValueProvided[i] ? headerValues[i] : (existing ? existing->customHeaders[i].value : std::string());
        }
      } else if (existing) {
        opdsServer.customHeaders[i] = existing->customHeaders[i];
      }
    }

    OPDS_STORE.updateServer(static_cast<size_t>(idx), opdsServer);
    LOG_DBG("WEB", "Updated OPDS server at index %d", idx);
  } else {
    opdsServer.password = password;

    if (hasHeadersField) {
      for (size_t i = 0; i < OpdsServer::MAX_CUSTOM_HEADERS; i++) {
        opdsServer.customHeaders[i].name = headerNames[i];
        opdsServer.customHeaders[i].value = headerValues[i];
      }
    }

    if (!OPDS_STORE.addServer(opdsServer)) {
      server->send(400, "text/plain", "Cannot add server (limit reached)");
      return;
    }
    LOG_DBG("WEB", "Added new OPDS server: %s", opdsServer.name.c_str());
  }

  server->send(200, "text/plain", "OK");
}

// Uses POST (not HTTP DELETE) because ESP32 WebServer doesn't support DELETE with body.
void CrossPointWebServer::handleDeleteOpdsServer() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return;
  }

  const String body = server->arg("plain");
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return;
  }

  if (!doc["index"].is<int>()) {
    server->send(400, "text/plain", "Missing index");
    return;
  }

  int idx = doc["index"].as<int>();
  if (idx < 0 || idx >= static_cast<int>(OPDS_STORE.getCount())) {
    server->send(400, "text/plain", "Invalid server index");
    return;
  }

  OPDS_STORE.removeServer(static_cast<size_t>(idx));
  LOG_DBG("WEB", "Deleted OPDS server at index %d", idx);
  server->send(200, "text/plain", "OK");
}

// ---- Wi-Fi Credentials API ----

void CrossPointWebServer::handleGetWifiNetworks() const {
  const auto credentials = WIFI_STORE.getCredentialSummaries();

  // Stream JSON array incrementally to avoid allocating the full response in memory
  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  server->sendContent("[");

  char output[320];
  constexpr size_t outputSize = sizeof(output);
  JsonDocument doc;

  for (size_t i = 0; i < credentials.size(); i++) {
    doc.clear();
    doc["index"] = i;
    doc["ssid"] = credentials[i].ssid;
    // Never expose Wi-Fi passwords over the API — only indicate whether one is set
    doc["hasPassword"] = credentials[i].hasPassword;
    doc["isLastConnected"] = credentials[i].isLastConnected;

    const size_t written = serializeJson(doc, output, outputSize);
    if (written >= outputSize) continue;

    if (i > 0) server->sendContent(",");
    server->sendContent(output);
    yield();                          // Yield to allow WiFi and other tasks to process during a slow send
    resetTaskWatchdogIfSubscribed();  // Reset watchdog: each sendContent() is a blocking network write
  }

  server->sendContent("]");
  server->sendContent("");
  LOG_DBG("WEB", "Served Wi-Fi credentials API (%zu network(s))", credentials.size());
}

void CrossPointWebServer::handlePostWifiNetwork() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return;
  }

  const String body = server->arg("plain");
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return;
  }

  std::string ssid = doc["ssid"] | std::string("");
  if (ssid.empty()) {
    server->send(400, "text/plain", "SSID is required");
    return;
  }

  // The password field is optional in the JSON payload. When absent (vs. present but empty),
  // preserve the existing password for updates. Empty passwords are valid for open networks.
  bool hasPasswordField = doc["password"].is<const char*>() || doc["password"].is<std::string>();
  std::string password = doc["password"] | std::string("");

  if (doc["index"].is<int>()) {
    int idx = doc["index"].as<int>();
    if (idx < 0) {
      server->send(400, "text/plain", "Invalid network index");
      return;
    }
    const auto credential = WIFI_STORE.getCredentialAt(static_cast<size_t>(idx));
    if (!credential) {
      server->send(400, "text/plain", "Invalid network index");
      return;
    }

    const std::string oldSsid = credential->ssid;
    if (!hasPasswordField) {
      password = credential->password;
    }

    bool ok = true;
    if (oldSsid != ssid) {
      ok = WIFI_STORE.removeCredential(oldSsid) && WIFI_STORE.addCredential(ssid, password);
    } else {
      ok = WIFI_STORE.addCredential(ssid, password);
    }

    if (!ok) {
      server->send(400, "text/plain", "Failed to update Wi-Fi network");
      return;
    }

    LOG_DBG("WEB", "Updated Wi-Fi network at index %d (SSID: %s)", idx, ssid.c_str());
  } else {
    if (!WIFI_STORE.addCredential(ssid, password)) {
      server->send(400, "text/plain", "Cannot add network (limit reached)");
      return;
    }
    LOG_DBG("WEB", "Added Wi-Fi network: %s", ssid.c_str());
  }

  server->send(200, "text/plain", "OK");
}

// Uses POST (not HTTP DELETE) because ESP32 WebServer doesn't support DELETE with body.
void CrossPointWebServer::handleDeleteWifiNetwork() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return;
  }

  const String body = server->arg("plain");
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return;
  }

  if (!doc["index"].is<int>()) {
    server->send(400, "text/plain", "Missing index");
    return;
  }

  int idx = doc["index"].as<int>();
  if (idx < 0) {
    server->send(400, "text/plain", "Invalid network index");
    return;
  }
  const auto ssid = WIFI_STORE.getSsidAt(static_cast<size_t>(idx));
  if (!ssid) {
    server->send(400, "text/plain", "Invalid network index");
    return;
  }

  if (!WIFI_STORE.removeCredential(*ssid)) {
    server->send(400, "text/plain", "Failed to delete Wi-Fi network");
    return;
  }

  LOG_DBG("WEB", "Deleted Wi-Fi network at index %d (SSID: %s)", idx, ssid->c_str());
  server->send(200, "text/plain", "OK");
}

// ---------------------------------------------------------------------------
// Browser-side plugins (JS on the SD card)
// ---------------------------------------------------------------------------

namespace {

// A path component is safe if it has no separators or parent refs.
bool safeComponent(const String& s) {
  return !s.isEmpty() && s.indexOf('/') < 0 && s.indexOf('\\') < 0 && s.indexOf("..") < 0;
}

const char* pluginContentType(const String& file) {
  if (file.endsWith(".js")) return "application/javascript";
  if (file.endsWith(".css")) return "text/css";
  if (file.endsWith(".html")) return "text/html";
  if (file.endsWith(".json")) return "application/json";
  if (file.endsWith(".svg")) return "image/svg+xml";
  return "application/octet-stream";
}

}  // namespace

bool CrossPointWebServer::readJsonBody(JsonDocument& out) const {
  if (!server->hasArg("plain")) {
    server->send(400, "application/json", "{\"error\":\"missing body\"}");
    return false;
  }
  if (deserializeJson(out, server->arg("plain")) != DeserializationError::Ok) {
    server->send(400, "application/json", "{\"error\":\"bad json\"}");
    return false;
  }
  return true;
}

void CrossPointWebServer::sendJson(const JsonDocument& doc) const {
  String out;
  if (!out.reserve(measureJson(doc))) {
    LOG_ERR("WEB", "OOM: JSON response");
    server->send(503, "application/json", "{\"error\":\"out of memory\"}");
    return;
  }
  serializeJson(doc, out);
  server->send(200, "application/json", out);
}

bool CrossPointWebServer::rejectIfPluginsDisabled() const {
  if (SETTINGS.pluginsEnabled) return false;
  server->send(403, "text/plain", "plugin system disabled");
  return true;
}

// GET /api/plugins -> [{ "name", "title", "mount" }, ...]. Only plugins with a
// plugin.js are listed (the page loads it); optional manifest.json supplies the
// title and mount point.
void CrossPointWebServer::handlePluginList() const {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();

  for (const auto& e : PluginLocations::scanPlugins()) {
    if (!e.hasPluginJs) continue;
    JsonObject obj = arr.add<JsonObject>();
    obj["name"] = e.name;
    obj["dir"] = e.dir;         // the plugin keeps its own files here
    obj["title"] = e.name;      // overridden by manifest below
    obj["mount"] = "settings";  // default mount point
    std::string manifest;
    if (e.hasManifest && Storage.readFileToString("WEB", e.dir + "/manifest.json", 64 * 1024, manifest)) {
      JsonDocument m;
      if (deserializeJson(m, manifest) == DeserializationError::Ok) {
        if (m["title"].is<const char*>()) obj["title"] = m["title"];
        if (m["mount"].is<const char*>()) obj["mount"] = m["mount"];
      }
    }
  }

  sendJson(doc);
}

// GET /plugin?name=<plugin>&file=<file> -> serve /.crosspoint/plugins/<plugin>/<file>
void CrossPointWebServer::handlePluginFile() const {
  const String name = server->arg("name");
  const String file = server->arg("file");
  if (!safeComponent(name) || !safeComponent(file)) {
    server->send(400, "text/plain", "bad plugin path");
    return;
  }
  const std::string pluginDir = PluginLocations::findPluginDir(name.c_str());
  if (pluginDir.empty()) {
    server->send(404, "text/plain", "not found");
    return;
  }
  const std::string path = pluginDir + "/" + file.c_str();
  HalFile f = Storage.open(path.c_str(), O_RDONLY);
  if (!f || !f.isOpen() || f.isDirectory()) {
    server->send(404, "text/plain", "not found");
    return;
  }

  // A content hash, not size and date: without a set clock files can share a
  // timestamp, and a plugin update can keep the same size.
  MD5Builder md5;
  md5.begin();
  uint8_t chunk[512];
  int got;
  while ((got = f.read(chunk, sizeof(chunk))) > 0) {
    md5.add(chunk, static_cast<size_t>(got));
    resetTaskWatchdogIfSubscribed();
  }
  if (got < 0 || !f.seek(0)) {
    LOG_ERR("WEB", "Plugin file read failed: %s", path.c_str());
    server->send(500, "text/plain", "Failed to read file");
    return;
  }
  md5.calculate();
  const String etag = "\"" + md5.toString() + "\"";
  // no-cache: the browser keeps the file but revalidates it on every load.
  server->sendHeader("ETag", etag);
  server->sendHeader("Cache-Control", "no-cache");
  if (server->header("If-None-Match") == etag) {
    server->send(304);
    return;
  }
  server->setContentLength(f.size());
  server->send(200, pluginContentType(file), "");
  streamFileToClient(f);
}

// POST /api/relay {plugin, method, url, headers:{}, body}
//   -> 200 with the upstream body raw, its status in X-Relay-Status and its
//      headers in X-Relay-Headers ([[name, value], ...] JSON, duplicates kept)
// Lets a plugin make an outbound HTTP(S) call the browser can't (CORS): the
// device makes it via SecureNet. Sending the body raw avoids escaping it into
// JSON on the device; CrossPoint.relay() rebuilds {status, headers, body}.
void CrossPointWebServer::handleRelay() {
  if (rejectIfPluginsDisabled()) return;
  JsonDocument req;
  if (!readJsonBody(req)) return;
  const String plugin = req["plugin"] | "";
  const std::string url = req["url"] | "";
  const std::string method = req["method"] | "GET";
  if (!safeComponent(plugin) || url.empty()) {
    server->send(400, "application/json", "{\"error\":\"missing plugin/url\"}");
    return;
  }
  pluginhttp::Headers headers;
  pluginhttp::readHeaders(req["headers"], headers);
  const std::string body = req["body"] | "";
  // All values needed below now have independent storage. Drop both copies of
  // the inbound JSON before wolfSSL allocates its handshake working set.
  req.clear();
  req.shrinkToFit();
  releaseRequestArguments(server.get());

  suspendTransferServices();
  ScopedCleanup resumeServices{[this] { resumeTransferServices(); }};
  LOG_DBG("WEB", "Relay TLS start: heap %u, max block %u: %s", (unsigned)ESP.getFreeHeap(),
          (unsigned)ESP.getMaxAllocHeap(), url.c_str());

  // One bounded body buffer; larger payloads use /api/fetch. This task is
  // subscribed to the task WDT for the whole web-server session, so feed it
  // while a slow peer keeps the request waiting.
  static constexpr size_t RELAY_BODY_LIMIT = 32 * 1024;
  String respBody;
  pluginhttp::Headers respHeaders;
  const int status =
      pluginhttp::request(nullptr, url, method, body, headers, respBody, RELAY_BODY_LIMIT, &respHeaders, [] {
        resetTaskWatchdogIfSubscribed();
        return false;  // never aborts; only feeds
      });
  // Transport failure, a truncated body, or one over the cap / out of memory
  // (the reason is logged by pluginhttp).
  if (status < 0) {
    server->send(502, "application/json", "{\"error\":\"relay failed; large bodies need /api/fetch\"}");
    return;
  }

  JsonDocument headersDoc;
  JsonArray headerArray = headersDoc.to<JsonArray>();
  for (const auto& h : respHeaders) {
    JsonArray pair = headerArray.add<JsonArray>();
    pair.add(h.first);
    pair.add(h.second);
  }
  String headersJson;
  serializeJson(headersDoc, headersJson);
  server->sendHeader("X-Relay-Status", String(status));
  server->sendHeader("X-Relay-Headers", headersJson);
  server->send(200, "application/octet-stream", respBody);
}

namespace {}  // namespace

// POST /api/crypto {op, ...base64 fields...} -> {data|public|private|key|cert, ...}
// Generic wolfSSL primitives (hash, random, AES, RSA, PKCS#12) a plugin can use.
// Stateless; keys are base64 in the request/reply.
void CrossPointWebServer::handleCrypto() {
  if (rejectIfPluginsDisabled()) return;
  using namespace freeink::content;
  JsonDocument req;
  if (!readJsonBody(req)) return;
  const std::string_view op = req["op"] | "";
  const auto sendOom = [this](const char* operation) {
    LOG_ERR("WEB", "OOM: crypto %s", operation);
    server->send(503, "application/json", "{\"error\":\"out of memory\"}");
  };
  struct Bytes {
    std::unique_ptr<uint8_t[]> data;
    size_t size = 0;
    // Never null, so an empty field is still a valid zero-length input.
    const uint8_t* ptr() const {
      static constexpr uint8_t EMPTY = 0;
      return data ? data.get() : &EMPTY;
    }
  };
  // Nothrow decode of a base64 field: a bundle-sized input under heap pressure
  // must fail the op, not abort() the device (-fno-exceptions). The cap keeps
  // a LAN client from posting a multi-megabyte value; crypto inputs (keys,
  // certs, PKCS#12 bundles) are a few KB.
  bool decodeOom = false;
  auto dec = [&](const char* field) {
    static constexpr size_t MAX_CRYPTO_FIELD = 64 * 1024;
    Bytes out;
    const char* v = req[field].as<const char*>();
    const size_t encodedLen = v ? strlen(v) : 0;
    if (encodedLen == 0 || encodedLen > MAX_CRYPTO_FIELD) return out;
    const size_t cap = encodedLen * 3 / 4 + 3;
    out.data = makeUniqueNoThrow<uint8_t[]>(cap);
    if (!out.data) decodeOom = true;
    const int32_t n = out.data ? base64Decode(v, encodedLen, out.data.get(), cap) : -1;
    out.size = n < 0 ? 0 : static_cast<size_t>(n);
    return out;
  };

  JsonDocument resp;
  bool encodeFailed = false;
  const auto setEncoded = [&](const char* name, const uint8_t* data, size_t size) {
    const uint8_t empty = 0;
    if (size == 0) data = &empty;
    const String encoded = base64::encode(data, size);
    if ((size && encoded.isEmpty()) || encoded == "-FAIL-") {
      encodeFailed = true;
      return;
    }
    resp[name] = encoded;
  };
  const auto setEncodedVector = [&](const char* name, const std::vector<uint8_t>& data) {
    setEncoded(name, data.data(), data.size());
  };

  WolfsslCrypto c;

  if (op == "random") {
    static constexpr int MAX_RANDOM_BYTES = 4096;  // generous for keys/salts/tokens; blocks a runaway allocation
    const int n = std::clamp(static_cast<int>(req["len"] | 16), 0, MAX_RANDOM_BYTES);
    auto out = makeUniqueNoThrow<uint8_t[]>(n);
    if (n && !out) {
      sendOom("random output");
      return;
    }
    if (n) c.randomBytes(out.get(), n);
    const uint8_t empty = 0;
    setEncoded("data", n ? out.get() : &empty, n);
  } else if (op == "sha1") {
    const Bytes d = dec("data");
    if (decodeOom) return sendOom("input");
    uint8_t h[20];
    c.sha1(d.ptr(), d.size, h);
    setEncoded("data", h, 20);
  } else if (op == "aesenc" || op == "aesdec") {
    const Bytes k = dec("key"), iv = dec("iv"), d = dec("data");
    if (decodeOom) return sendOom("input");
    if (k.size != 16 || iv.size != 16) {
      resp["error"] = "key/iv must be 16 bytes";
    } else if (op == "aesenc") {
      const size_t outSize = ((d.size / 16) + 1) * 16;
      auto out = makeUniqueNoThrow<uint8_t[]>(outSize);
      // Pad inside the output buffer; the SDK helper allocates a second copy.
      auto aes = makeUniqueNoThrow<Aes>();
      if (!out || !aes) return sendOom("AES output");
      memcpy(out.get(), d.ptr(), d.size);
      memset(out.get() + d.size, static_cast<int>(outSize - d.size), outSize - d.size);
      if (wc_AesSetKey(aes.get(), k.ptr(), 16, iv.ptr(), AES_ENCRYPTION) == 0 &&
          wc_AesCbcEncrypt(aes.get(), out.get(), out.get(), outSize) == 0)
        setEncoded("data", out.get(), outSize);
      else
        resp["error"] = "aesenc failed";
    } else if (d.size % 16 != 0) {
      resp["error"] = "data not block-aligned";
    } else {
      auto out = makeUniqueNoThrow<uint8_t[]>(d.size);
      if (d.size && !out) {
        return sendOom("AES output");
      }
      uint8_t empty = 0;
      if (c.aes128CbcDecrypt(k.ptr(), iv.ptr(), d.ptr(), d.size, d.size ? out.get() : &empty))
        setEncoded("data", d.size ? out.get() : &empty, d.size);
      else
        resp["error"] = "aesdec failed";
    }
  } else if (op == "sha256") {
    const Bytes d = dec("data");
    if (decodeOom) return sendOom("input");
    uint8_t h[32];
    c.sha256(d.ptr(), d.size, h);
    setEncoded("data", h, 32);
  } else if (op == "rsadec") {
    // Raw private-key operation with a caller-supplied PKCS#8 key; the caller
    // removes the padding.
    const Bytes priv = dec("private"), d = dec("data");
    if (decodeOom) return sendOom("input");
    static constexpr size_t MAX_MODULUS = 512;
    auto out = makeUniqueNoThrow<uint8_t[]>(MAX_MODULUS);
    if (!out) return sendOom("RSA output");
    const int32_t n = c.rsaPrivateRaw(priv.ptr(), priv.size, d.ptr(), d.size, out.get(), MAX_MODULUS);
    if (n > 0)
      setEncoded("data", out.get(), static_cast<size_t>(n));
    else
      resp["error"] = "rsadec failed";
  } else if (op == "keygen") {
    RsaKeyPairDer kp;
    if (c.rsaGenerate(&kp)) {
      setEncodedVector("public", kp.spki);
      setEncodedVector("private", kp.pkcs8);
    } else {
      resp["error"] = "keygen failed: " + c.lastError;
    }
  } else if (op == "pubencrypt") {
    const Bytes cert = dec("cert"), d = dec("data");
    if (decodeOom) return sendOom("input");
    auto out = makeUniqueNoThrow<uint8_t[]>(512);  // off the stack; RSA output up to 4096-bit
    if (!out) {
      return sendOom("RSA output");
    }
    size_t olen = 0;
    if (c.rsaPublicEncrypt(cert.ptr(), cert.size, d.ptr(), d.size, out.get(), 512, &olen))
      setEncoded("data", out.get(), olen);
    else
      resp["error"] = "pubencrypt failed: " + c.lastError + " (cert " + std::to_string(cert.size) + "B, data " +
                      std::to_string(d.size) + "B)";
  } else if (op == "sign") {
    const Bytes priv = dec("private"), h = dec("hash");
    if (decodeOom) return sendOom("input");
    uint8_t sig[128];
    if (h.size != 20)
      resp["error"] = "hash must be 20 bytes";
    else if (c.rsaPrivateSignRaw(priv.ptr(), priv.size, h.ptr(), sig))
      setEncoded("data", sig, 128);
    else
      resp["error"] = "sign failed";
  } else if (op == "pkcs12") {
    const Bytes p12 = dec("data");
    if (decodeOom) return sendOom("input");
    const std::string pw = req["password"] | "";
    // The decoded bundle no longer depends on the request document. Reclaim
    // its large base64 string before the KDF and certificate parsing begin.
    req.clear();
    std::vector<uint8_t> key, cert;
    if (p12.size == 0) {
      resp["error"] = "pkcs12 failed: bundle missing, invalid, or out of memory";
    } else if (c.pkcs12Extract(p12.ptr(), p12.size, pw, &key, &cert)) {
      setEncodedVector("key", key);
      setEncodedVector("cert", cert);
    } else {
      resp["error"] = "pkcs12 failed: " + c.lastError;
    }
  } else {
    resp["error"] = "unknown op";
  }

  if (encodeFailed || resp.overflowed()) {
    return sendOom("response");
  }
  sendJson(resp);
}

// POST /api/fetch {plugin, url, dest, headers?, offset?, maxBytes?, method?, body?}
//   -> {status, bytes, complete, total?, error?, body?}
// Device downloads a URL straight to SD, so a large body never passes through
// the browser.
void CrossPointWebServer::handleFetch() {
  if (rejectIfPluginsDisabled()) return;
  JsonDocument req;
  if (!readJsonBody(req)) return;
  const std::string url = req["url"] | "";
  const std::string dest = req["dest"] | "";
  const size_t requestedOffset = req["offset"] | 0;
  size_t segmentLimit = req["maxBytes"] | 0;
  static constexpr size_t FETCH_MAX_SEGMENT_SIZE = 4 * 1024 * 1024;
  if (segmentLimit > FETCH_MAX_SEGMENT_SIZE) segmentLimit = FETCH_MAX_SEGMENT_SIZE;
  if (url.empty() || !protectedpaths::isPluginPath(dest)) {
    server->send(400, "application/json", "{\"error\":\"bad url/dest\"}");
    return;
  }
  const JsonVariantConst methodField = req["method"];
  if (!methodField.isNull() && !methodField.is<const char*>()) {
    server->send(400, "application/json", "{\"error\":\"method must be a string\"}");
    return;
  }
  std::string method = methodField | "GET";
  std::transform(method.begin(), method.end(), method.begin(),
                 [](unsigned char c) { return static_cast<char>(toupper(c)); });
  // HEAD would wait for a body that never comes; other verbs are not plugin downloads.
  if (method != "GET" && method != "POST" && method != "PUT" && method != "PATCH" && method != "DELETE") {
    server->send(400, "application/json", "{\"error\":\"unsupported method\"}");
    return;
  }
  // The body stays in DRAM, and goes out as one TLS record, while the session
  // needs its heap: keep it small, and check it before copying.
  static constexpr size_t FETCH_MAX_REQUEST_BODY = 4 * 1024;
  const JsonVariantConst bodyField = req["body"];
  if (!bodyField.isNull() && !bodyField.is<const char*>()) {
    server->send(400, "application/json", "{\"error\":\"body must be a string\"}");
    return;
  }
  // JsonString keeps the decoded length, so a \u0000 in the body is sent too.
  const JsonString rawBody = bodyField.as<JsonString>();
  if (rawBody.size() > FETCH_MAX_REQUEST_BODY) {
    server->send(400, "application/json", "{\"error\":\"body over 4KB\"}");
    return;
  }
  const std::string requestBody = rawBody.isNull() ? std::string() : std::string(rawBody.c_str(), rawBody.size());
  // Only a GET without a body resumes and follows redirects. Any other request
  // is sent once: replaying it could repeat its effect, and its headers must
  // not follow a redirect.
  const bool resumable = method == "GET" && requestBody.empty();
  if (!resumable && (requestedOffset != 0 || segmentLimit != 0)) {
    server->send(400, "application/json", "{\"error\":\"offset and maxBytes need a GET without a body\"}");
    return;
  }

  pluginhttp::Headers requestHeaders;
  pluginhttp::readHeaders(req["headers"], requestHeaders);
  req.clear();
  req.shrinkToFit();
  releaseRequestArguments(server.get());

  // Stage in <dest>.part so an interrupted or abandoned download never sits
  // under the real name, and an existing dest survives until the new copy is complete.
  const std::string part = dest + ".part";
  HalFile file;
  if (requestedOffset == 0) {
    // Mirror handlePluginFs(): create missing parents so a plugin's first fetch
    // into a fresh subfolder (e.g. /.crosspoint/plugins/<name>/) doesn't fail
    // before anything has a chance to create it.
    const size_t lastSlash = dest.rfind('/');
    if (lastSlash != std::string::npos && lastSlash > 0) {
      Storage.ensureDirectoryExists(dest.substr(0, lastSlash).c_str());
    }
    Storage.remove(part.c_str());
    if (!Storage.openFileForWrite("PLG", part, file)) {
      server->send(500, "application/json", "{\"error\":\"cannot create file\"}");
      return;
    }
  } else {
    file = Storage.open(part.c_str(), O_RDWR | O_AT_END);
    const size_t existingSize = file ? file.size() : 0;
    if (!file || existingSize != requestedOffset) {
      if (file) file.close();
      char msg[96];
      snprintf(msg, sizeof(msg), "{\"error\":\"offset mismatch\",\"bytes\":%u}", (unsigned)existingSize);
      server->send(409, "application/json", msg);
      return;
    }
  }

  // Resume and Range-restart handling live in fetchResumable (ResumableFetch.h).
  suspendTransferServices();
  ScopedCleanup resumeServices{[this] { resumeTransferServices(); }};
  WifiPowerSaveGuard psGuard;

  size_t written = requestedOffset;
  size_t nextHeapLog = written;
  bool sdFull = false;
  bool segmentBoundary = false;
  bool rangeUnsupported = false;
  const unsigned long fetchStartedAt = millis();
  unsigned long lastBrowserHeartbeat = fetchStartedAt;
  bool browserResponseStarted = false;

  // A phone may discard an HTTP response that sends no bytes for several
  // minutes even while the device is actively downloading upstream. Start a
  // chunked JSON response only once the operation becomes long-running, then
  // send JSON whitespace to keep that browser-facing connection active.
  const auto keepBrowserAlive = [this, &browserResponseStarted, &lastBrowserHeartbeat]() {
    const unsigned long now = millis();
    if (now - lastBrowserHeartbeat < 5000) return;
    lastBrowserHeartbeat = now;
    if (!server->client().connected()) return;
    if (!browserResponseStarted) {
      server->setContentLength(CONTENT_LENGTH_UNKNOWN);
      server->send(200, "application/json", "");
      browserResponseStarted = true;
    }
    server->sendContent(" \n", 2);
  };
  const auto sendFetchResult = [this, &browserResponseStarted](int code, const String& payload) {
    if (!browserResponseStarted) {
      server->send(code, "application/json", payload);
      return;
    }
    if (server->client().connected()) {
      server->sendContent(payload);
      server->sendContent("", 0);
    }
  };

  freeink::FetchOptions options;
  options.startOffset = requestedOffset;
  freeink::FetchSink sink;
  sink.write = [&](const uint8_t* data, size_t len) {
    resetTaskWatchdogIfSubscribed();
    const size_t writeLen = segmentLimit > 0 ? std::min(len, requestedOffset + segmentLimit - written) : len;
    if (file.write(data, writeLen) != writeLen) {
      sdFull = true;
      return false;
    }
    written += writeLen;
    // Heap trajectory during the transfer: a steady value rules RAM out of a
    // mid-body failure; a falling one implicates it.
    if (written >= nextHeapLog) {
      LOG_DBG("WEB", "Fetch %u bytes, heap %u", (unsigned)written, (unsigned)ESP.getFreeHeap());
      nextHeapLog = written + 1024 * 1024;
    }
    keepBrowserAlive();
    // A bounded segment stops here; the next browser request resumes from
    // `written` with Range.
    if (segmentLimit > 0 && written - requestedOffset >= segmentLimit) {
      segmentBoundary = true;
      return false;
    }
    return true;
  };
  sink.rewind = [&] {
    // Range ignored: the body restarts from byte 0, which only a transfer
    // that has not yet reported progress to the browser can follow.
    if (requestedOffset > 0) {
      rangeUnsupported = true;
      return false;
    }
    file.close();
    written = 0;
    return Storage.openFileForWrite("PLG", part, file);
  };
  // A failed single request's first bytes, so the plugin can tell why. The
  // resumable GET's transport discards error bodies.
  static constexpr size_t FETCH_ERROR_BODY_LIMIT = 512;
  std::string errorBody;
  const auto feedWatchdog = [&] {
    resetTaskWatchdogIfSubscribed();
    keepBrowserAlive();
    return false;  // never aborts; only feeds
  };
  const auto configureClient = [](freeink::SecureHttpClient& http) {
    http.setUserAgent("CrossPoint");
    // The SecureNet transport ships no CA bundle, so peer verification always
    // fails (wolfSSL -188); skip it like HttpDownloader does. Traffic stays
    // TLS-encrypted, just unauthenticated — matching the prior library-lending flow.
    http.setInsecure();
    // Some delivery servers assemble books on the fly and can stall mid-body
    // while packaging; the default 15s no-data timeout truncates those downloads.
    http.setTimeout(60000);
  };
  freeink::FetchResult result;
  if (resumable) {
    result = freeink::fetchResumable(
        url, options,
        [&](freeink::SecureHttpClient& http, const bool sameOrigin) {
          configureClient(http);
          // The plugin's headers (typically its Authorization) stay with the
          // starting origin; a redirect to another server gets none of them.
          if (sameOrigin && !requestHeaders.empty()) {
            // Handshake before the client copies the headers: a several-KB session
            // cookie would otherwise take heap the handshake needs. A failed connect
            // is retried, and reported, by the request itself.
            http.connect(feedWatchdog);
            for (const auto& header : requestHeaders) http.addHeader(header.first, header.second);
          }
        },
        sink,
        // The write callback only runs when bytes arrive; with the 60s no-data
        // timeout a server stall would starve this task's WDT subscription.
        // shouldAbort is polled in every wait loop, and by connect().
        feedWatchdog);
  } else {
    freeink::SecureHttpClient http;  // redirects are not followed (SDK default)
    configureClient(http);
    if (http.begin(url)) {
      // Same reason as above: handshake before copying the headers.
      if (!requestHeaders.empty()) http.connect(feedWatchdog);
      for (const auto& header : requestHeaders) http.addHeader(header.first, header.second);
      result.status = http.sendRequest(
          method.c_str(), reinterpret_cast<const uint8_t*>(requestBody.data()), requestBody.size(),
          [&](const uint8_t* data, size_t len) {
            const int status = http.getStatus();
            if (status >= 200 && status < 300) return sink.write(data, len);
            errorBody.append(reinterpret_cast<const char*>(data),
                             std::min(len, FETCH_ERROR_BODY_LIMIT - errorBody.size()));
            resetTaskWatchdogIfSubscribed();
            return errorBody.size() < FETCH_ERROR_BODY_LIMIT;  // stop once the limit is kept
          },
          feedWatchdog);
      result.bytes = written;
      result.total = http.hasContentLength() ? http.getContentLength() : 0;
      result.stopped = sdFull;
      result.complete = result.status >= 200 && result.status < 300 && http.responseComplete() && !sdFull;
    } else {
      result.status = -1;
    }
  }
  if (file.isOpen()) {
    file.flush();
    file.close();
  }
  const int status = result.status;
  const size_t totalExpected = result.total;
  bool complete = result.complete || (segmentBoundary && totalExpected > 0 && written >= totalExpected);

  const bool ok2xx = status >= 200 && status < 300;
  // A bounded segment ended mid-body: the browser requests the next one, so
  // the .part stays and nothing is installed yet.
  const bool midSegment = segmentBoundary && !complete && ok2xx;

  if (!complete && ok2xx && !midSegment) {
    Storage.remove(part.c_str());
    char msg[96];
    const char* error = sdFull ? "sd write failed" : rangeUnsupported ? "range unsupported" : "download truncated";
    // complete:false matters once the heartbeat has committed HTTP 200 chunked:
    // it is the only signal fetchToSd()'s resume loop still sees on this path
    // (it then detects zero progress and throws instead of returning success).
    snprintf(msg, sizeof(msg), "{\"error\":\"%s\",\"bytes\":%u,\"complete\":false}", error, (unsigned)written);
    LOG_ERR("WEB", "Fetch failed after %u bytes in %lu ms: %s", (unsigned)written, millis() - fetchStartedAt,
            url.c_str());
    sendFetchResult(502, msg);
    return;
  }

  JsonDocument resp;
  if (!ok2xx) {
    Storage.remove(part.c_str());
    resp["error"] = status < 0 ? "transport failure" : "http status";
    // The cap may have cut a UTF-8 character: drop its partial tail.
    errorBody.resize(utf8SafeTruncateBuffer(errorBody.data(), static_cast<int>(errorBody.size())));
    if (!errorBody.empty()) resp["body"] = errorBody;
  } else if (complete && !Storage.replaceFile(part.c_str(), dest.c_str())) {
    Storage.remove(part.c_str());
    complete = false;
    resp["error"] = "sd write failed";
  } else if (complete && library::isLibraryBookFile(dest)) {
    library::markLibraryIndexDirty();
  }
  resp["status"] = status;
  resp["bytes"] = written;
  resp["complete"] = complete;
  if (totalExpected > 0) resp["total"] = totalExpected;
  String out;
  serializeJson(resp, out);
  const bool browserConnected = server->client().connected();
  LOG_INF("WEB", "Fetch %s: %u bytes in %lu ms, browser %s: %s",
          midSegment ? "segment done"
          : complete ? "complete"
                     : "failed",
          (unsigned)written, millis() - fetchStartedAt, browserConnected ? "connected" : "disconnected", url.c_str());
  sendFetchResult(200, out);
}

// POST /api/plugin-fs?plugin=<name>&path=<path> with the file contents as a
// multipart file part. A plugin writes a small file to SD. Multipart, not a raw
// body: WebServer turns a plain body into a NUL-terminated String (truncating
// binary data) and buffers all of it first, while file parts stream in chunks.
void CrossPointWebServer::handlePluginFsUpload() {
  static constexpr size_t MAX_PLUGIN_FILE = 256 * 1024;
  auto& st = pluginFsUpload;
  const HTTPUpload& part = server->upload();
  const auto fail = [&st](const int status, const char* error) {
    if (st.file.isOpen()) st.file.close();  // explicit: remove follows on the same path
    if (!st.tmp.empty()) Storage.remove(st.tmp.c_str());
    st.errorStatus = status;
    st.error = error;
  };

  switch (part.status) {
    case UPLOAD_FILE_START: {
      if (st.file.isOpen()) st.file.close();
      st.path = server->arg("path").c_str();
      st.tmp.clear();
      st.bytes = 0;
      st.started = true;
      st.errorStatus = 0;
      st.error = nullptr;
      if (!SETTINGS.pluginsEnabled) {
        fail(403, "plugin system disabled");
        return;
      }
      const String plugin = server->arg("plugin");
      if (!safeComponent(plugin) || !protectedpaths::isPluginPath(st.path)) {
        LOG_ERR("WEB", "Rejected plugin file write: plugin='%s' path='%s'", plugin.c_str(), st.path.c_str());
        fail(400, "bad path");
        return;
      }
      // ensureDirectoryExists() creates missing parents along the way, so this
      // covers any depth under /.crosspoint/plugins/<name>/... in one call.
      const size_t lastSlash = st.path.rfind('/');
      if (lastSlash != std::string::npos && lastSlash > 0) {
        Storage.ensureDirectoryExists(st.path.substr(0, lastSlash).c_str());
      }
      st.tmp = st.path + ".tmp";
      Storage.remove(st.tmp.c_str());
      if (!Storage.openFileForWrite("PLG", st.tmp, st.file)) fail(500, "cannot write");
      return;
    }
    case UPLOAD_FILE_WRITE:
      if (st.errorStatus) return;
      if (part.currentSize > MAX_PLUGIN_FILE - st.bytes) {
        fail(413, "too large");
        return;
      }
      resetTaskWatchdogIfSubscribed();
      if (st.file.write(part.buf, part.currentSize) != part.currentSize) {
        fail(500, "sd write failed");
        return;
      }
      st.bytes += part.currentSize;
      return;
    case UPLOAD_FILE_END:
      if (st.errorStatus) return;
      st.file.close();
      // An empty body must not replace existing credentials with nothing.
      if (st.bytes == 0) {
        fail(400, "empty body");
      } else if (!Storage.replaceFile(st.tmp.c_str(), st.path.c_str())) {
        fail(500, "sd write failed");
      } else if (library::isLibraryBookFile(st.path)) {
        library::markLibraryIndexDirty();
      }
      return;
    case UPLOAD_FILE_ABORTED:
      fail(400, "upload aborted");
      return;
  }
}

void CrossPointWebServer::handlePluginFs() {
  auto& st = pluginFsUpload;
  if (!SETTINGS.pluginsEnabled && !st.started) {
    server->send(403, "text/plain", "plugin system disabled");
    return;
  }
  if (!st.started) {
    server->send(400, "application/json", "{\"error\":\"missing file part\"}");
  } else if (st.errorStatus) {
    char msg[64];
    snprintf(msg, sizeof(msg), "{\"error\":\"%s\"}", st.error);
    server->send(st.errorStatus, "application/json", msg);
  } else {
    JsonDocument resp;
    resp["ok"] = true;
    resp["bytes"] = st.bytes;
    sendJson(resp);
  }
  st.started = false;
}

// POST /api/book-key {path, key (base64, 16 or 32 bytes), expires?} -> {ok}
// Stores a protected book's content key, wrapped to this device, as
// "<path>.key" for the reader to open the book with.
void CrossPointWebServer::handleBookKey() {
  if (rejectIfPluginsDisabled()) return;
  JsonDocument req;
  if (!readJsonBody(req)) return;
  const std::string path = req["path"] | "";
  const char* keyB64 = req["key"] | "";
  const int64_t expires = req["expires"] | static_cast<int64_t>(0);
  uint8_t key[bookkey::MAX_KEY_LEN];
  const int32_t n = freeink::content::base64Decode(keyB64, strlen(keyB64), key, sizeof(key));
  if (!protectedpaths::isPluginPath(path) || (n != 16 && n != 32) || expires < 0) {
    server->send(400, "application/json", "{\"error\":\"bad path/key\"}");
    return;
  }
  if (!bookkey::write(path, key, static_cast<size_t>(n), expires)) {
    server->send(500, "application/json", "{\"error\":\"cannot store key\"}");
    return;
  }
  server->send(200, "application/json", "{\"ok\":true}");
}

// Served even while plugins are disabled: its empty state tells the user how to enable them.
void CrossPointWebServer::handlePluginsPage() const {
  sendStaticContent(server.get(), PluginsPageHtml, sizeof(PluginsPageHtml), PluginsPageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served plugins page");
}

void CrossPointWebServer::handlePluginRunnerPage() const {
  if (rejectIfPluginsDisabled()) return;
  sendStaticContent(server.get(), RunnerPageHtml, sizeof(RunnerPageHtml), RunnerPageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served plugin runner page");
}

CrossPointWebServer::PluginJob* CrossPointWebServer::allocPluginJob() {
  PluginJob* best = nullptr;
  for (auto& job : pluginJobs) {
    if (job.state == JOB_EMPTY) return &job;
    const bool finished = job.state == JOB_DONE || job.state == JOB_ERROR;
    if (finished && (!best || job.updatedAt < best->updatedAt)) best = &job;
  }
  return best;
}

// POST /api/plugin-jobs {plugin, action, args?} -> {id}
void CrossPointWebServer::handlePluginJobSubmit() {
  if (rejectIfPluginsDisabled()) return;
  JsonDocument req;
  if (!readJsonBody(req)) return;
  const String plugin = req["plugin"] | "";
  const String action = req["action"] | "";
  // The claim response embeds action without JSON escaping.
  const auto identifierSafe = [](const String& s) {
    for (const char c : s) {
      if (!isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '.') return false;
    }
    return !s.isEmpty();
  };
  if (!safeComponent(plugin) || !identifierSafe(action) || plugin.length() >= sizeof(PluginJob::plugin) ||
      action.length() >= sizeof(PluginJob::action) ||
      (!req["args"].isNull() && measureJson(req["args"]) >= sizeof(PluginJob::args))) {
    server->send(400, "application/json", "{\"error\":\"bad plugin/action/args\"}");
    return;
  }
  PluginJob* job = allocPluginJob();
  if (!job) {
    server->send(503, "application/json", "{\"error\":\"job queue full\"}");
    return;
  }
  *job = PluginJob{};
  job->id = nextPluginJobId++;
  job->state = JOB_PENDING;
  job->updatedAt = millis();
  snprintf(job->plugin, sizeof(job->plugin), "%s", plugin.c_str());
  snprintf(job->action, sizeof(job->action), "%s", action.c_str());
  if (!req["args"].isNull()) serializeJson(req["args"], job->args, sizeof(job->args));
  LOG_INF("WEB", "Plugin job %u queued: %s/%s", (unsigned)job->id, job->plugin, job->action);
  char msg[48];
  snprintf(msg, sizeof(msg), "{\"id\":%u}", (unsigned)job->id);
  server->send(200, "application/json", msg);
}

// GET /api/plugin-jobs/claim?plugin=<name> -> {id, action, args} or {id:0}
void CrossPointWebServer::handlePluginJobClaim() {
  if (rejectIfPluginsDisabled()) return;
  const String plugin = server->arg("plugin");
  const uint32_t now = millis();
  for (auto& job : pluginJobs) {
    if (job.state == JOB_RUNNING && now - job.updatedAt > PLUGIN_JOB_LEASE_MS) {
      job.state = JOB_PENDING;
      job.updatedAt = now;
      LOG_INF("WEB", "Plugin job %u lease expired; requeued", (unsigned)job.id);
    }
    if (job.state != JOB_PENDING || plugin != job.plugin) continue;
    job.state = JOB_RUNNING;
    job.claim = nextPluginJobClaim++;
    job.updatedAt = now;
    const std::string msg = "{\"id\":" + std::to_string(job.id) + ",\"claim\":" + std::to_string(job.claim) +
                            ",\"action\":\"" + job.action + "\",\"args\":" + (job.args[0] ? job.args : "{}") + "}";
    server->send(200, "application/json", msg.c_str());
    return;
  }
  server->send(200, "application/json", "{\"id\":0}");
}

// POST /api/plugin-jobs/complete {id, claim, ok, result?} -> {ok}
// 409 when `claim` is stale: the lease expired and another runner re-claimed
// the job, so this late result must not overwrite that runner's.
void CrossPointWebServer::handlePluginJobComplete() {
  if (rejectIfPluginsDisabled()) return;
  JsonDocument req;
  if (!readJsonBody(req)) return;
  const uint32_t id = req["id"] | 0;
  const uint32_t claim = req["claim"] | 0;
  for (auto& job : pluginJobs) {
    if (job.id != id) continue;
    if (job.state == JOB_DONE || job.state == JOB_ERROR) {
      server->send(200, "application/json", "{\"ok\":true}");
      return;
    }
    if (job.state != JOB_RUNNING) break;
    if (job.claim != claim) {
      LOG_INF("WEB", "Plugin job %u: stale completion ignored", (unsigned)id);
      server->send(409, "application/json", "{\"error\":\"stale claim\"}");
      return;
    }
    job.state = (req["ok"] | false) ? JOB_DONE : JOB_ERROR;
    job.updatedAt = millis();
    job.result[0] = '\0';
    if (!req["result"].isNull()) {
      if (measureJson(req["result"]) >= sizeof(job.result)) {
        strcpy(job.result, "{\"error\":\"result too large\"}");
      } else {
        serializeJson(req["result"], job.result, sizeof(job.result));
      }
    }
    LOG_INF("WEB", "Plugin job %u %s", (unsigned)id, job.state == JOB_DONE ? "done" : "failed");
    server->send(200, "application/json", "{\"ok\":true}");
    return;
  }
  server->send(404, "application/json", "{\"error\":\"no such running job\"}");
}

// GET /api/plugin-jobs/status?id=<n> -> {id, state, result}
void CrossPointWebServer::handlePluginJobStatus() {
  if (rejectIfPluginsDisabled()) return;
  const uint32_t id = strtoul(server->arg("id").c_str(), nullptr, 10);
  static constexpr const char* STATE_NAMES[] = {"empty", "pending", "running", "done", "error"};
  for (auto& job : pluginJobs) {
    if (job.id != id || job.state == JOB_EMPTY) continue;
    const std::string msg = "{\"id\":" + std::to_string(id) + ",\"state\":\"" + STATE_NAMES[job.state] +
                            "\",\"result\":" + (job.result[0] ? job.result : "null") + "}";
    server->send(200, "application/json", msg.c_str());
    return;
  }
  // Unknown: never existed, or its slot was recycled after completion.
  char msg[64];
  snprintf(msg, sizeof(msg), "{\"id\":%u,\"state\":\"unknown\",\"result\":null}", (unsigned)id);
  server->send(200, "application/json", msg);
}

// WebSocket callback trampoline
void CrossPointWebServer::wsEventCallback(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  if (wsInstance) {
    wsInstance->onWebSocketEvent(num, type, payload, length);
  }
}

// WebSocket event handler for fast binary uploads
// Protocol:
//   1. Client sends TEXT message: "START:<filename>:<size>:<path>"
//   2. Client sends BINARY messages with file data chunks
//   3. Server sends TEXT "PROGRESS:<received>:<total>" after each chunk
//   4. Server sends TEXT "DONE" or "ERROR:<message>" when complete
void CrossPointWebServer::onWebSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  if ((type == WStype_TEXT || type == WStype_BIN) && bookmove::pending()) {
    wsServer->sendTXT(num, "ERROR:Book move needs recovery; upload blocked");
    return;
  }
  switch (type) {
    case WStype_DISCONNECTED:
      LOG_DBG("WS", "Client %u disconnected", num);
      // Only clean up if this is the client that owns the active upload.
      // A new client may have already started a fresh upload before this
      // DISCONNECTED event fires (race condition on quick cancel + retry).
      if (num == wsUploadClientNum && wsUploadInProgress && wsUploadFile) {
        abortWsUpload("WS");
      }
      break;

    case WStype_CONNECTED: {
      LOG_DBG("WS", "Client %u connected", num);
      break;
    }

    case WStype_TEXT: {
      // Parse control messages
      String msg = String((char*)payload);
      LOG_DBG("WS", "Text from client %u: %s", num, msg.c_str());

      if (msg.startsWith("START:")) {
        // Reject any START while an upload is already active to prevent
        // leaking the open wsUploadFile handle (owning client re-START included)
        if (wsUploadInProgress) {
          wsServer->sendTXT(num, "ERROR:Upload already in progress");
          break;
        }

        // Parse: START:<filename>:<size>:<path>
        int firstColon = msg.indexOf(':', 6);
        int secondColon = msg.indexOf(':', firstColon + 1);

        if (firstColon > 0 && secondColon > 0) {
          wsUploadFileName = msg.substring(6, firstColon);
          if (!FsHelpers::isSafePathComponent(wsUploadFileName)) {
            LOG_DBG("WS", "START rejected: invalid filename '%s'", wsUploadFileName.c_str());
            wsServer->sendTXT(num, "ERROR:Invalid file name");
            return;
          }
          String sizeToken = msg.substring(firstColon + 1, secondColon);
          bool sizeValid = sizeToken.length() > 0;
          int digitStart = (sizeValid && sizeToken[0] == '+') ? 1 : 0;
          if (digitStart > 0 && sizeToken.length() < 2) sizeValid = false;
          for (int i = digitStart; i < (int)sizeToken.length() && sizeValid; i++) {
            if (!isdigit((unsigned char)sizeToken[i])) sizeValid = false;
          }
          if (!sizeValid) {
            LOG_DBG("WS", "START rejected: invalid size token '%s'", sizeToken.c_str());
            wsServer->sendTXT(num, "ERROR:Invalid START format");
            return;
          }
          wsUploadSize = sizeToken.toInt();
          wsUploadPath = normalizeWebPath(msg.substring(secondColon + 1));
          wsUploadReceived = 0;
          wsLastProgressSent = 0;
          wsUploadStartTime = millis();

          String filePath = wsUploadPath;
          if (!filePath.endsWith("/")) filePath += "/";
          filePath += wsUploadFileName;
          if (protectedpaths::isSensitivePath(filePath.c_str(), protectedpaths::PathAccess::Write)) {
            wsServer->sendTXT(num, "ERROR:Cannot write protected items");
            return;
          }

          resetTaskWatchdogIfSubscribed();
          if (Storage.exists(filePath.c_str())) {
            LOG_DBG("WS", "Upload collision: %s", filePath.c_str());
            wsServer->sendTXT(num, "ERROR:File already exists: " + wsUploadFileName);
            return;
          }

          LOG_DBG("WS", "Starting upload: %s (%d bytes) to %s", wsUploadFileName.c_str(), wsUploadSize,
                  filePath.c_str());

          // Open file for writing
          resetTaskWatchdogIfSubscribed();
          if (!Storage.openFileForWrite("WS", filePath, wsUploadFile)) {
            wsServer->sendTXT(num, "ERROR:Failed to create file");
            wsUploadInProgress = false;
            wsUploadClientNum = 255;
            return;
          }
          resetTaskWatchdogIfSubscribed();

          // Zero-byte upload: complete immediately without waiting for BIN frames
          if (wsUploadSize == 0) {
            // Explicit close() required: file-scope global persists beyond function scope
            wsUploadFile.close();

            LOG_DBG("WS", "Zero-byte upload complete: %s", filePath.c_str());
            const bool refreshed = clearUploadedBookCache(filePath.c_str());
            if (library::isLibraryBookFile(filePath.c_str())) library::markLibraryIndexDirty();
            if (!refreshed) {
              wsServer->sendTXT(num, "ERROR:File saved, but the EPUB cache could not be refreshed");
              break;
            }
            wsLastCompleteName = wsUploadFileName;
            wsLastCompleteSize = 0;
            wsLastCompleteAt = millis();
            wsServer->sendTXT(num, "DONE");
            wsLastProgressSent = 0;
            break;
          }

          wsUploadClientNum = num;
          wsUploadInProgress = true;
          wsServer->sendTXT(num, "READY");
        } else {
          wsServer->sendTXT(num, "ERROR:Invalid START format");
        }
      }
      break;
    }

    case WStype_BIN: {
      if (!wsUploadInProgress || !wsUploadFile || num != wsUploadClientNum) {
        wsServer->sendTXT(num, "ERROR:No upload in progress");
        return;
      }

      // Write binary data directly to file
      size_t remaining = wsUploadSize - wsUploadReceived;
      if (length > remaining) {
        abortWsUpload("WS");
        wsServer->sendTXT(num, "ERROR:Upload overflow");
        return;
      }
      resetTaskWatchdogIfSubscribed();
      size_t written = wsUploadFile.write(payload, length);
      resetTaskWatchdogIfSubscribed();

      if (written != length) {
        abortWsUpload("WS");
        wsServer->sendTXT(num, "ERROR:Write failed - disk full?");
        return;
      }

      wsUploadReceived += written;

      // Send progress update (every 64KB or at end)
      if (wsUploadReceived - wsLastProgressSent >= 65536 || wsUploadReceived >= wsUploadSize) {
        String progress = "PROGRESS:" + String(wsUploadReceived) + ":" + String(wsUploadSize);
        wsServer->sendTXT(num, progress);
        wsLastProgressSent = wsUploadReceived;
      }

      // Check if upload complete
      if (wsUploadReceived >= wsUploadSize) {
        // Explicit close() required: file-scope global persists beyond function scope
        wsUploadFile.close();
        wsUploadInProgress = false;
        wsUploadClientNum = 255;

        unsigned long elapsed = millis() - wsUploadStartTime;
        float kbps = (elapsed > 0) ? (wsUploadSize / 1024.0) / (elapsed / 1000.0) : 0;

        LOG_DBG("WS", "Upload complete: %s (%d bytes in %lu ms, %.1f KB/s)", wsUploadFileName.c_str(), wsUploadSize,
                elapsed, kbps);

        // Clear epub cache after uploading the file
        String filePath = wsUploadPath;
        if (!filePath.endsWith("/")) filePath += "/";
        filePath += wsUploadFileName;
        const bool refreshed = clearUploadedBookCache(filePath.c_str());
        if (library::isLibraryBookFile(filePath.c_str())) library::markLibraryIndexDirty();
        if (!refreshed) {
          wsServer->sendTXT(num, "ERROR:File saved, but the EPUB cache could not be refreshed");
          break;
        }
        wsLastCompleteName = wsUploadFileName;
        wsLastCompleteSize = wsUploadSize;
        wsLastCompleteAt = millis();

        wsServer->sendTXT(num, "DONE");
        wsLastProgressSent = 0;
      }
      break;
    }

    default:
      break;
  }
}

// --- Font management handlers ---

void CrossPointWebServer::handleFontsPage() const {
  sendStaticContent(server.get(), FontsPageHtml, sizeof(FontsPageHtml), FontsPageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served fonts page");
}

void CrossPointWebServer::handleFontList() const {
  // Pick up any uploads/deletes that happened since the last reader load.
  if (!const_cast<SdCardFontSystem&>(sdFontSystem).refreshIfDirty()) {
    server->send(503, "application/json", "{\"error\":\"Font list unavailable; retry.\"}");
    return;
  }
  const auto& families = sdFontSystem.registry().getFamilies();

  // Stream one family per chunk: with many families, the whole document plus
  // its serialized copy does not fit in the heap of a DRAM-only board.
  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  char head[80];
  // Vector (.ttf/.otf) fonts need PSRAM to stay resident; DRAM-only boards
  // only take pre-rendered .cpfont uploads.
  snprintf(head, sizeof(head), "{\"maxFamilies\":%d,\"vectorFonts\":%s,\"families\":[",
           SdCardFontRegistry::MAX_SD_FAMILIES, HalMemory::getPsramHeap().totalBytes > 0 ? "true" : "false");
  server->sendContent(head);

  JsonDocument doc;
  // Reused for every family; reallocated only for a larger entry (a few hundred bytes).
  std::unique_ptr<char[]> buf;
  size_t bufSize = 0;
  for (const auto& family : families) {
    doc.clear();
    doc["name"] = family.name;

    JsonArray sizes = doc["sizes"].to<JsonArray>();
    for (uint8_t s : family.availableSizes()) {
      sizes.add(s);
    }

    JsonArray files = doc["files"].to<JsonArray>();
    char path[SdCardFontFamilyInfo::PATH_BUFFER_SIZE];
    for (const auto& file : family.files) {
      if (!family.filePath(file, path, sizeof(path))) continue;
      JsonObject fileObj = files.add<JsonObject>();
      // Extract filename from full path
      const char* name = strrchr(path, '/');
      fileObj["name"] = name ? name + 1 : path;

      // Stat the file for size
      HalFile f;
      if (Storage.openFileForRead("WEB", path, f)) {
        fileObj["size"] = static_cast<unsigned long>(f.size());
        f.close();
      } else {
        fileObj["size"] = 0;
      }
    }

    const size_t len = 1 + measureJson(doc);  // leading comma + entry
    if (!doc.overflowed() && len + 1 > bufSize) {
      buf.reset();  // free first so two buffers are never held at once
      buf.reset(new (std::nothrow) char[len + 1]);
      bufSize = buf ? len + 1 : 0;
    }
    if (doc.overflowed() || !buf) {
      // Leave the JSON unterminated so the page reports a failed load, not a short list.
      LOG_ERR("WEB", "OOM: font list entry");
      server->sendContent("");
      return;
    }
    buf[0] = ',';
    serializeJson(doc, buf.get() + 1, bufSize - 1);
    const size_t skip = &family == &families.front() ? 1 : 0;  // no comma before the first entry
    server->sendContent(buf.get() + skip, len - skip);
    yield();
    resetTaskWatchdogIfSubscribed();  // each sendContent() is a blocking network write
  }

  server->sendContent("]}");
  server->sendContent("");
}

void CrossPointWebServer::handleFontUploadData() {
  HTTPUpload& upload = server->upload();

  switch (upload.status) {
    case UPLOAD_FILE_START: {
      resetTaskWatchdogIfSubscribed();
      String family = server->arg("family");
      fontUpload.file = HalFile();
      fontUpload.familyName.clear();
      fontUpload.filePath.clear();
      fontUpload.valid = false;
      fontUpload.magicChecked = false;
      fontUpload.isVector = false;
      fontUpload.bytesWritten = 0;
      fontUpload.bufferPos = 0;
      fontUpload.buffer.reset();

      if (!FontInstaller::isValidFamilyName(family.c_str())) {
        LOG_ERR("WEB", "Invalid font family name: %s", family.c_str());
        break;
      }

      String filename = upload.filename;
      filename.replace(' ', '_');
      // Validate filename: rejects path traversal (../, /, \) and enforces
      // a .cpfont/.ttf/.otf basename of alphanumeric + hyphen + underscore.
      // Without this an attacker could supply
      // "../../.crosspoint/settings.json" as a "filename" and have it written
      // outside the fonts directory. Vector fonts need PSRAM to stay
      // resident, so DRAM-only boards only accept .cpfont.
      const bool psramCapable = HalMemory::getPsramHeap().totalBytes > 0;
      fontUpload.isVector = psramCapable && FontInstaller::isValidVectorFontFilename(filename.c_str());
      if (!fontUpload.isVector && !FontInstaller::isValidCpfontFilename(filename.c_str())) {
        LOG_ERR("WEB", "Invalid font filename: %s", filename.c_str());
        break;
      }

      fontUpload.familyName = family.c_str();

      // Create a temporary FontInstaller for directory creation
      FontInstaller installer(sdFontSystem.registry());
      if (!installer.ensureFamilyDir(family.c_str())) {
        LOG_ERR("WEB", "Failed to create font family dir");
        break;
      }

      fontUpload.buffer = makeUniqueNoThrow<uint8_t[]>(FontUploadState::BUFFER_SIZE);
      if (!fontUpload.buffer) {
        LOG_ERR("WEB", "OOM: font upload buffer");
        break;
      }

      char path[128];
      FontInstaller::buildFontPath(family.c_str(), filename.c_str(), path, sizeof(path));
      fontUpload.filePath = path;

      if (!Storage.openFileForWrite("WEB", path, fontUpload.file)) {
        LOG_ERR("WEB", "Failed to open font file for write: %s", path);
        fontUpload.buffer.reset();
        break;
      }

      fontUpload.valid = true;
      LOG_DBG("WEB", "Font upload started: %s -> %s", filename.c_str(), path);
      break;
    }

    case UPLOAD_FILE_WRITE: {
      if (dropUploadIfCancelled() || !fontUpload.valid) break;
      resetTaskWatchdogIfSubscribed();

      // Validate magic bytes on first chunk only
      if (!fontUpload.magicChecked && upload.currentSize >= 8) {
        bool magicOk;
        if (fontUpload.isVector) {
          // sfnt versions: 0x00010000 (TrueType), "OTTO" (CFF), "true" (Apple)
          static constexpr uint8_t kTtfMagic[4] = {0x00, 0x01, 0x00, 0x00};
          magicOk = memcmp(upload.buf, kTtfMagic, 4) == 0 || memcmp(upload.buf, "OTTO", 4) == 0 ||
                    memcmp(upload.buf, "true", 4) == 0;
        } else {
          magicOk = memcmp(upload.buf, "CPFONT\0\0", 8) == 0;
        }
        if (!magicOk) {
          LOG_ERR("WEB", "Invalid font magic bytes");
          fontUpload.valid = false;
          break;
        }
        fontUpload.magicChecked = true;
      }

      // Buffer writes for efficiency
      size_t remaining = upload.currentSize;
      const uint8_t* src = upload.buf;
      while (remaining > 0) {
        size_t space = FontUploadState::BUFFER_SIZE - fontUpload.bufferPos;
        size_t chunk = (remaining < space) ? remaining : space;
        memcpy(fontUpload.buffer.get() + fontUpload.bufferPos, src, chunk);
        fontUpload.bufferPos += chunk;
        src += chunk;
        remaining -= chunk;

        if (fontUpload.bufferPos >= FontUploadState::BUFFER_SIZE) {
          if (fontUpload.file.write(fontUpload.buffer.get(), fontUpload.bufferPos) != fontUpload.bufferPos) {
            LOG_ERR("WEB", "Font upload write failed: %s", fontUpload.filePath.c_str());
            fontUpload.valid = false;
            break;
          }
          fontUpload.bytesWritten += fontUpload.bufferPos;
          fontUpload.bufferPos = 0;
          resetTaskWatchdogIfSubscribed();
        }
      }
      break;
    }

    case UPLOAD_FILE_END: {
      // Flush remaining buffer
      if (fontUpload.valid && fontUpload.bufferPos > 0) {
        if (fontUpload.file.write(fontUpload.buffer.get(), fontUpload.bufferPos) != fontUpload.bufferPos) {
          LOG_ERR("WEB", "Font upload write failed: %s", fontUpload.filePath.c_str());
          fontUpload.valid = false;
        }
        fontUpload.bytesWritten += fontUpload.bufferPos;
        fontUpload.bufferPos = 0;
      }
      if (fontUpload.file.isOpen()) {
        fontUpload.file.close();
      }
      fontUpload.bufferPos = 0;
      fontUpload.buffer.reset();

      if (!fontUpload.valid && !fontUpload.filePath.empty()) {
        Storage.remove(fontUpload.filePath.c_str());
      }

      LOG_DBG("WEB", "Font upload end: valid=%d, %zu bytes", fontUpload.valid, fontUpload.bytesWritten);
      break;
    }

    case UPLOAD_FILE_ABORTED: {
      fontUpload.bufferPos = 0;
      fontUpload.buffer.reset();
      if (fontUpload.file) {
        fontUpload.file.close();
      }
      if (!fontUpload.filePath.empty()) {
        Storage.remove(fontUpload.filePath.c_str());
      }
      fontUpload.valid = false;
      LOG_DBG("WEB", "Font upload aborted");
      break;
    }
  }
}

void CrossPointWebServer::handleFontUpload() {
  if (fontUpload.valid) {
    sdFontSystem.markRegistryDirty();
    server->send(200, "application/json", "{\"ok\":true}");
    LOG_DBG("WEB", "Font upload complete: %s", fontUpload.filePath.c_str());
  } else {
    server->send(400, "application/json", "{\"error\":\"Invalid font file\"}");
  }
}

void CrossPointWebServer::handleFontDelete() {
  String body = server->arg("plain");
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);

  if (err || !doc["family"].is<const char*>()) {
    server->send(400, "application/json", "{\"error\":\"Invalid request\"}");
    return;
  }

  const char* familyName = doc["family"];
  FontInstaller installer(sdFontSystem.registry());
  auto result = installer.deleteFamily(familyName);

  if (result == FontInstaller::Error::OK) {
    sdFontSystem.markRegistryDirty();
    server->send(200, "application/json", "{\"ok\":true}");
    LOG_DBG("WEB", "Deleted font family: %s", familyName);
  } else {
    server->send(500, "application/json", "{\"error\":\"Delete failed\"}");
    LOG_ERR("WEB", "Failed to delete font family: %s", familyName);
  }
}
