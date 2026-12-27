#include "CloudLink.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <string.h>

#include "../core/Log.h"
#include "../core/PriorityGuard.h"
#include "../core/Tasks.h"
#include "../core/System.h"
#include "../core/Version.h"
#include "../identity/DeviceIdentity.h"
#include "../shutter/JsonCommand.h"
#include "../device/Device.h"
#include "../sync/SyncManager.h"
#include "CloudServer.h"

namespace sc {
namespace {
constexpr const char* kTag = "cloud";
constexpr const char* kNamespace = "sc_cloud";
constexpr uint32_t kTaskStack = 10240;  // TLS handshake
constexpr int kHttpTimeoutMs = 15000;
constexpr size_t kMaxAnswer = 1024;
constexpr uint32_t kRestartMs = 1500;  // time for the app to hear that it worked
constexpr uint16_t kKeepaliveS = 45;
}  // namespace

// Owned by the task until `done`, then by the main loop.
struct CloudLink::Job {
  String request;
  String answer;
  int status = 0;
  char error[cloud::kErrorLen] = {};
  std::atomic<bool> done{false};
};

void CloudLink::begin(const Context& ctx) {
  ctx_ = ctx;
  if (!kHasServer) {
    SC_LOGW(kTag, "Off: no server address in src/cloud/CloudServer.h");
    return;
  }
  SC_LOGI(kTag, "Server %s (%s build)", kApiUrl, kBuildName);
  if (load()) connect();
  else SC_LOGI(kTag, "Not in an account yet: add the device in the app");
}

bool CloudLink::connect() {
  char will[sizeof(account_.baseTopic) + 8];
  snprintf(will, sizeof(will), "%s/status", account_.baseTopic);
  MqttService::Broker b = {};
  b.uri = account_.url;
  b.clientId = ctx_.identity->deviceId();  // the broker accepts this device under no other name
  b.user = account_.user;
  b.password = account_.password;
  b.willTopic = will;
  b.keepaliveS = kKeepaliveS;
  return mqtt_.begin(b);
}

// ------------------------------------------------------------ joining an account

bool CloudLink::bind(const char* token, const char*& error) {
  if (!kHasServer) return error = "no_server", false;
  if (!cloud::isToken(token)) return error = "bad_token", false;
  if (job_) return error = "busy", false;
  if (!WiFi.isConnected()) return error = "no_network", false;
  uint8_t key[32];
  if (!ctx_.identity->cloudKey(key)) return error = "storage", false;

  Job* job = new Job();
  JsonDocument doc;
  cloud::bindRequest(doc.to<JsonObject>(), ctx_.identity->deviceId(), key, token, ctx_.cfg->device.name, kDeviceType,
                     Device::highestNumber(), kFirmwareVersion);
  memset(key, 0, sizeof(key));
  serializeJson(doc, job->request);
  if (xTaskCreate(task, "cloud_bind", kTaskStack, job, kTlsPriority, nullptr) != pdPASS) {
    delete job;
    return error = "no_memory", false;
  }
  job_ = job;
  error_[0] = '\0';
  SC_LOGI(kTag, "Joining the account");
  return true;
}

// In a task of its own: https takes seconds and must not stop the shutters and buttons.
void CloudLink::task(void* arg) {
  Job& job = *static_cast<Job*>(arg);
  PriorityGuard::watchThisTask();
  {
    const String url = String(kApiUrl) + "/v1/bind";
    esp_http_client_config_t c = {};
    c.url = url.c_str();
    c.method = HTTP_METHOD_POST;
    c.timeout_ms = kHttpTimeoutMs;
    c.buffer_size = 2048;  // the longest header line of the answer must fit
    c.disable_auto_redirect = true;  // the request holds the device's secret: only to this address
    c.crt_bundle_attach = esp_crt_bundle_attach;  // the public authorities
    esp_http_client_handle_t http = esp_http_client_init(&c);
    esp_err_t err = http ? ESP_OK : ESP_ERR_NO_MEM;
    if (http) {
      esp_http_client_set_header(http, "Content-Type", "application/json");
      err = esp_http_client_open(http, job.request.length());
      if (err == ESP_OK && esp_http_client_write(http, job.request.c_str(), job.request.length()) !=
                               static_cast<int>(job.request.length()))
        err = ESP_FAIL;
      if (err == ESP_OK && esp_http_client_fetch_headers(http) < 0) err = ESP_FAIL;
      if (err == ESP_OK) {
        job.status = esp_http_client_get_status_code(http);
        char buf[128];
        int n;
        while ((n = esp_http_client_read(http, buf, sizeof(buf))) > 0 && job.answer.length() + n <= kMaxAnswer)
          job.answer.concat(buf, n);
      }
      esp_http_client_close(http);
      esp_http_client_cleanup(http);
    }
    if (err != ESP_OK) {
      SC_LOGE(kTag, "The server cannot be reached (%s)", esp_err_to_name(err));
      strlcpy(job.error, "server_unreachable", sizeof(job.error));
    }
  }
  job.done.store(true);  // from here on the job belongs to the main loop
  PriorityGuard::forgetThisTask();
  vTaskDelete(nullptr);
}

void CloudLink::finish() {
  Job* job = job_;
  job_ = nullptr;
  CloudAccount a;
  bool ok = false;
  if (job->error[0]) strlcpy(error_, job->error, sizeof(error_));
  else ok = cloud::bindResponse(job->status, job->answer.c_str(), ctx_.identity->deviceId(), a, error_);
  delete job;
  if (ok && !save(a)) {
    ok = false;
    strlcpy(error_, "storage", sizeof(error_));
  }
  if (!ok) {
    SC_LOGE(kTag, "Not added to the account: %s", error_);
    return;
  }
  const bool again = mqtt_.configured();
  account_ = a;
  memset(&a, 0, sizeof(a));
  SC_LOGI(kTag, "Added to the account");
  if (again) System::scheduleRestart(kRestartMs, "new access to the cloud");  // the old connection is still set up
  else if (connect()) mqtt_.start();
}

// ------------------------------------------------------------ the connection

void CloudLink::loop(uint32_t nowMs, bool wifiUp) {
  if (job_ && job_->done.load()) finish();
  mqtt_.loop(nowMs, wifiUp);
  // One pass after connecting: SyncManager has sent the complete state by then. The other
  // way round, everyone would see for a moment what was before the connection was lost,
  // for example a light on that is off since the restart.
  if (announceDue_ && mqtt_.connected()) announce();
  announceDue_ = mqtt_.takeConnectedEvent();
  MqttService::Message m;
  while (mqtt_.receive(m)) handle(m);

  const char* state = stateName();
  if (state != lastState_ || mqtt_.connected() != lastConnected_) {
    lastState_ = state;
    lastConnected_ = mqtt_.connected();
    ++revision_;
  }
}

void CloudLink::announce() {
  char t[sizeof(account_.baseTopic) + 16];
  snprintf(t, sizeof(t), "%s/+/set", account_.baseTopic);
  mqtt_.subscribe(t, 1);
  snprintf(t, sizeof(t), "%s/status", account_.baseTopic);
  mqtt_.publish(t, "online", true, 1);
}

void CloudLink::handle(const MqttService::Message& m) {
  const size_t n = strlen(account_.baseTopic);
  const char* rest = "";
  Device* device = strncmp(m.topic, account_.baseTopic, n) == 0 && m.topic[n] == '/'
                       ? Device::ofTopic(m.topic + n + 1, rest)
                       : nullptr;
  if (!device || strcmp(rest, "set") != 0) {
    SC_LOGW(kTag, "Ignored a message on %s", m.topic);
    return;
  }
  const unsigned number = device->number();
  JsonCommand c;
  if (!parseJsonCommand(m.payload, c)) {
    SC_LOGW(kTag, "Device %u: ignored a bad command", number);
    return;
  }
  if (expired(c.action, m.atMs, millis())) {
    SC_LOGW(kTag, "Device %u: ignored an old command", number);
    return;
  }
  if (ctx_.sync->duplicate(c.id, millis())) {
    SC_LOGI(kTag, "Device %u: command already executed, ignored", number);
    return;
  }
  device->command(c.action, c.position, CommandSource::Cloud);
}

const char* CloudLink::stateName() const {
  if (job_) return "joining";
  if (error_[0]) return "failed";
  if (!joined()) return "none";
  return mqtt_.refused() ? "refused" : "joined";  // refused: removed from the account
}

void CloudLink::toJson(JsonObject out) const {
  out["state"] = stateName();
  out["connected"] = mqtt_.connected();
  if (error_[0] && !job_) out["error"] = error_;
}

// ------------------------------------------------------------ storage

bool CloudLink::load() {
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return false;  // nothing stored yet
  const bool ok = prefs.getBytesLength("account") == sizeof(account_) &&
                  prefs.getBytes("account", &account_, sizeof(account_)) == sizeof(account_) && account_.valid();
  prefs.end();
  if (!ok) memset(&account_, 0, sizeof(account_));
  return ok;
}

bool CloudLink::save(const CloudAccount& a) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return false;
  const bool ok = prefs.putBytes("account", &a, sizeof(a)) == sizeof(a);
  prefs.end();
  return ok;
}

void CloudLink::erase() {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return;
  prefs.clear();
  prefs.end();
}

}  // namespace sc
