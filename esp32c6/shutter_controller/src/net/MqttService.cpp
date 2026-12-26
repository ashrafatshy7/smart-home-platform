#include "MqttService.h"

#include <esp_crt_bundle.h>
#include <esp_random.h>
#include <string.h>

#include "../core/Log.h"
#include "../core/PriorityGuard.h"
#include "../core/Tasks.h"
#include "../core/Types.h"

namespace sc {
namespace {
constexpr const char* kTag = "mqtt";
constexpr UBaseType_t kInboxDepth = 16;
constexpr int kBufferSize = 4096;  // discovery messages are ~1 KB, the settings ~1.5 KB
constexpr UBaseType_t kAckDepth = 16;
constexpr int kTaskStack = 8192;
// A refused login stays refused (the owner removed the device from the account):
// trying often would only cost the calculations of a TLS connection each time.
constexpr uint32_t kRefusedRetryMs = 5 * 60 * 1000;
// The client's own reconnect timer is set far beyond our longest backoff step,
// so only loop() (esp_mqtt_client_reconnect) decides when to try again.
constexpr int kClientReconnectMs = 30 * 60 * 1000;
}  // namespace

bool MqttService::begin(const Broker& broker) {
  inbox_ = xQueueCreate(kInboxDepth, sizeof(Message));
  acks_ = xQueueCreate(kAckDepth, sizeof(int));
  if (!inbox_ || !acks_) return false;

  // esp_mqtt_client_init copies every string.
  esp_mqtt_client_config_t c = {};
  c.broker.address.uri = broker.uri;
  // The broker's certificate must come from one of the public authorities.
  if (!strncmp(broker.uri, "mqtts://", 8)) c.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
  c.credentials.client_id = broker.clientId;
  if (broker.user[0]) c.credentials.username = broker.user;
  if (broker.password[0]) c.credentials.authentication.password = broker.password;
  c.session.keepalive = broker.keepaliveS;
  c.session.last_will.topic = broker.willTopic;
  c.session.last_will.msg = "offline";
  c.session.last_will.qos = 1;
  c.session.last_will.retain = 1;
  c.network.reconnect_timeout_ms = kClientReconnectMs;
  // Clean session (the default): the broker does not keep commands for us while
  // we are offline, so old commands are never replayed after a reconnect.
  c.session.disable_clean_session = false;
  c.task.priority = kTlsPriority;
  c.task.stack_size = kTaskStack;
  c.buffer.size = kBufferSize;
  c.buffer.out_size = kBufferSize;

  client_ = esp_mqtt_client_init(&c);
  if (!client_) {
    SC_LOGE(kTag, "Cannot create the MQTT client");
    return false;
  }
  esp_mqtt_client_register_event(client_, MQTT_EVENT_ANY, onEvent, this);
  SC_LOGI(kTag, "Broker %s as \"%s\"", broker.uri, broker.clientId);
  return true;
}

void MqttService::start() {
  if (!client_ || started_) return;
  started_ = esp_mqtt_client_start(client_) == ESP_OK;
  if (!started_) SC_LOGE(kTag, "Cannot start the MQTT client");
}

void MqttService::loop(uint32_t nowMs, bool wifiUp) {
  if (!client_ || !started_) {
    wifiWasUp_ = wifiUp;
    return;
  }
  if (disconnectedEvent_.exchange(false) && !connected()) {
    const uint32_t step = backoff_.next(esp_random());
    const uint32_t delay = refused() ? kRefusedRetryMs : step;
    waiting_ = true;
    reconnectAtMs_ = nowMs + delay;
    SC_LOGI(kTag, "Reconnecting in %lu ms (attempt %lu)", static_cast<unsigned long>(delay),
            static_cast<unsigned long>(backoff_.attempts()));
  }
  if (wifiUp && !wifiWasUp_ && waiting_) {
    backoff_.reset();  // the network is back: try now
    reconnectAtMs_ = nowMs;
  }
  wifiWasUp_ = wifiUp;
  if (!waiting_ || !wifiUp || connected() || !timeReached(nowMs, reconnectAtMs_)) return;
  waiting_ = false;
  // Only while the client waits for us (after a disconnect): never blocks.
  if (esp_mqtt_client_reconnect(client_) != ESP_OK) {
    // Not in the waiting state (yet): look again shortly.
    waiting_ = true;
    reconnectAtMs_ = nowMs + 1000;
  }
}

bool MqttService::takeAck(int& msgId) { return acks_ && xQueueReceive(acks_, &msgId, 0) == pdTRUE; }

void MqttService::onEvent(void* arg, esp_event_base_t, int32_t, void* data) {
  static_cast<MqttService*>(arg)->handle(static_cast<esp_mqtt_event_handle_t>(data));
}

// Runs in the MQTT client's task.
void MqttService::handle(esp_mqtt_event_handle_t e) {
  switch (e->event_id) {
    case MQTT_EVENT_BEFORE_CONNECT:
      PriorityGuard::watchThisTask();  // the calculations of the TLS connection follow
      break;
    case MQTT_EVENT_CONNECTED:
      refused_.store(false);
      connected_.store(true);
      connectedEvent_.store(true);
      disconnectedEvent_.store(false);
      SC_LOGI(kTag, "Connected");
      break;
    case MQTT_EVENT_DISCONNECTED:
      if (connected_.exchange(false)) SC_LOGW(kTag, "Disconnected");
      disconnectedEvent_.store(true);  // also after a failed connection attempt
      break;
    case MQTT_EVENT_PUBLISHED: {
      const int id = e->msg_id;
      if (acks_) xQueueSend(acks_, &id, 0);
      break;
    }
    case MQTT_EVENT_ERROR:
      if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
        refused_.store(true);
        SC_LOGE(kTag, "Connection refused (code %d): check user and password",
                static_cast<int>(e->error_handle->connect_return_code));
      } else if (e->error_handle && e->error_handle->esp_tls_cert_verify_flags) {
        SC_LOGE(kTag, "The broker's certificate is not trusted (flags 0x%x)",
                static_cast<unsigned>(e->error_handle->esp_tls_cert_verify_flags));
      } else if (e->error_handle && e->error_handle->esp_tls_last_esp_err) {
        SC_LOGW(kTag, "No connection (%s)", esp_err_to_name(e->error_handle->esp_tls_last_esp_err));
      }
      break;
    case MQTT_EVENT_DATA: {
      // Our commands are short: ignore fragmented (large) messages.
      if (e->current_data_offset != 0 || e->data_len != e->total_data_len) break;
      if (e->retain) break;  // never act on retained commands (e.g. after a broker restart)
      Message m;
      const size_t tl = static_cast<size_t>(e->topic_len);
      const size_t dl = static_cast<size_t>(e->data_len);
      if (tl >= sizeof(m.topic) || dl >= sizeof(m.payload)) {  // a cut message could mean something else
        SC_LOGW(kTag, "Ignored a message that is too long (%u bytes)", static_cast<unsigned>(dl));
        break;
      }
      memcpy(m.topic, e->topic, tl);
      m.topic[tl] = '\0';
      memcpy(m.payload, e->data, dl);
      m.payload[dl] = '\0';
      m.atMs = millis();
      if (xQueueSend(inbox_, &m, 0) != pdTRUE) dropped_.fetch_add(1);
      break;
    }
    default:
      break;
  }
}

bool MqttService::receive(Message& out) { return inbox_ && xQueueReceive(inbox_, &out, 0) == pdTRUE; }

bool MqttService::publish(const char* topic, const char* payload, bool retain, int qos) {
  return publishId(topic, payload, retain, qos) >= 0;
}

int MqttService::publishId(const char* topic, const char* payload, bool retain, int qos) {
  if (!client_ || !connected()) return -1;
  // enqueue: never blocks the caller; the MQTT task sends it.
  return esp_mqtt_client_enqueue(client_, topic, payload, 0, qos, retain ? 1 : 0, true);
}

bool MqttService::subscribe(const char* topic, int qos) {
  if (!client_ || !connected()) return false;
  return esp_mqtt_client_subscribe_single(client_, topic, qos) >= 0;
}

int MqttService::outboxBytes() const { return client_ ? esp_mqtt_client_get_outbox_size(client_) : 0; }

const char* MqttService::stateName() const {
  if (!client_) return "not set up";
  if (connected()) return "connected";
  return refused_.load() ? "login refused (check user and password)" : "not connected";
}

}  // namespace sc
