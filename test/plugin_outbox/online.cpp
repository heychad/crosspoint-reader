#include <algorithm>
#include <cassert>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

uint32_t now;
uint32_t millis() { return now; }
struct {
  bool pluginsEnabled = true;
} SETTINGS;
constexpr int WL_CONNECTED = 1;
struct {
  int state = 0;
  int status() const { return state; }
} WiFi;
struct HalGPIO {
  enum { BTN_BACK, BTN_POWER };
};
struct {
  bool touch = false, key = false;
  bool isTouchHeldAt(float&, float&) const { return touch; }
  bool isPressed(uint8_t k) const { return key && k == HalGPIO::BTN_POWER; }
} gpio;
struct RenderLock {
  enum class Mode { Try };
  explicit RenderLock(Mode) {}
  static inline bool available = true;
  bool ownsLock() const { return available; }
};

namespace filechecksum {
enum class State { Pending, Done };
}
struct Checksum {
  filechecksum::State value = filechecksum::State::Pending;
  filechecksum::State state() const { return value; }
};
struct Server {
  bool busy = false;
  Server& client() { return *this; }
  bool connected() const { return busy; }
};
struct CrossPointWebServer {
  bool running = true;
  Server* server = nullptr;
  bool wsUploadInProgress = false;
  struct {
    bool file = false;
  } upload;
  uint32_t lastHttpRequestAt = 0;
  Checksum* fileChecksum = nullptr;
  bool inventory = false;
  bool idleForPluginDelivery() const;
};
#define FREEINK_DEVICE_X4PRO 1
#define CROSSPOINT_EXPERIMENTAL_INVENTORY 1
#include "web_idle.inc"

struct Activity {
  bool allow = true;
  CrossPointWebServer* web = nullptr;
  bool allowsOnlinePluginDelivery() const { return allow && (!web || web->idleForPluginDelivery()); }
};
struct ActivityManager {
  enum class PendingAction { None, Push };
  PendingAction pendingAction = PendingAction::None;
  Activity* currentActivity = nullptr;
  std::vector<Activity*> stackActivities;
  bool allowsOnlinePluginDelivery() const;
} activityManager;
#include "activity_idle.inc"

struct GfxRenderer {};
std::map<std::string, std::string> queues;
std::vector<std::string> attempts;
bool rejectAck = false;
namespace pluginoutbox {
bool read(const std::string& path, std::string& raw) {
  raw = queues.at(path);
  return !raw.empty();
}
bool acknowledge(const std::string& path, const std::string& raw, size_t pos) {
  assert(raw == queues.at(path));
  if (rejectAck) return false;
  queues[path].erase(0, pos);
  return true;
}
}  // namespace pluginoutbox
namespace pluginhttp {
using Headers = std::vector<std::pair<std::string, std::string>>;
void loadTokenFromFile(int, int, std::string&) {}
void loadConfigFile(int, Headers&) {}
}  // namespace pluginhttp
namespace trustedtime {
void startSync() {}
}  // namespace trustedtime
namespace pluginevents {
struct Subscriber {
  const char* name;
};
constexpr size_t MAX_EVENT_PLUGINS = 3;
Subscriber subscribers[] = {{"a"}, {""}, {"b"}};
std::string outboxPath(const Subscriber& sub) { return sub.name; }
struct DrainManifest {
  std::vector<int> handlers{1};
  int tokenFile = 0, tokenPath = 0, configFile = 0;
};
bool loadDrainManifest(const Subscriber&, DrainManifest&) { return true; }
bool failA = true;
bool deliverLine(DrainManifest&, const std::string& text, std::string&, pluginhttp::Headers&, GfxRenderer*) {
  attempts.push_back(text);
  return !(failA && text == "a0");
}
int refreshes = 0;
void refreshSubscriptions() { ++refreshes; }
#define LOG_ERR(...)
#define LOG_DBG(...)
#include "drain.inc"
}  // namespace pluginevents
#include "poll.inc"

int main() {
  Activity fileTransfer, reading;
  reading.allow = false;
  Server server;
  CrossPointWebServer web;
  web.server = &server;
  fileTransfer.web = &web;
  activityManager.currentActivity = &fileTransfer;
  queues = {{"a", "a0\na1\n"}, {"b", "b0\nb1\n"}};
  auto poll = [](uint32_t elapsed) {
    now += elapsed;
    pollOnlinePluginEvents(false);
  };
  poll(29999);
  SETTINGS.pluginsEnabled = false;
  poll(1);
  SETTINGS.pluginsEnabled = true;
  poll(1000);  // disconnected
  WiFi.state = WL_CONNECTED;
  gpio.touch = true;
  poll(1000);
  gpio.touch = false;
  gpio.key = true;
  poll(1000);
  gpio.key = false;
  activityManager.currentActivity = &reading;
  poll(1000);
  activityManager.currentActivity = &fileTransfer;
  activityManager.stackActivities = {&reading};
  poll(1000);
  activityManager.stackActivities.clear();
  activityManager.pendingAction = ActivityManager::PendingAction::Push;
  poll(1000);
  activityManager.pendingAction = ActivityManager::PendingAction::None;
  RenderLock::available = false;
  poll(1000);
  RenderLock::available = true;
  server.busy = true;
  poll(1000);
  server.busy = false;
  web.upload.file = true;
  poll(1000);
  web.upload.file = false;
  web.wsUploadInProgress = true;
  poll(1000);
  web.wsUploadInProgress = false;
  Checksum checksum;
  web.fileChecksum = &checksum;
  poll(1000);
  checksum.value = filechecksum::State::Done;
  web.inventory = true;
  poll(1000);
  web.inventory = false;
  web.lastHttpRequestAt = now + 500;
  poll(1000);
  pollOnlinePluginEvents(true);
  poll(999);
  assert(attempts.empty() && pluginevents::refreshes == 0);
  poll(1);
  assert(attempts == std::vector<std::string>{"a0"});
  assert(queues["a"] == "a0\na1\n");
  poll(29999);
  assert(attempts.size() == 1);
  poll(1);
  assert(attempts.back() == "b0" && queues["b"] == "b1\n");
  pluginevents::failA = false;
  poll(30000);
  assert(attempts.back() == "a0" && queues["a"] == "a1\n");
  rejectAck = true;
  poll(30000);
  assert(attempts.back() == "b1" && queues["b"] == "b1\n");
  rejectAck = false;
  now = UINT32_MAX - 500;
  poll(0);
  poll(29999);
  assert(attempts.size() == 5);
  poll(1);
  assert((attempts == std::vector<std::string>{"a0", "b0", "a0", "b1", "a1", "b1"}));
  assert(queues["a"].empty() && queues["b"].empty());
  assert(pluginevents::refreshes == 6);
}
