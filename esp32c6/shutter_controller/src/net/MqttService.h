#pragma once
// Thin wrapper around the ESP-IDF MQTT client (built into the Arduino core, so no
// extra library). The client runs in its own task; received messages are queued
// and handled in the main loop, so all application state is only touched from
// one task.
//
// Reconnection (3.0): the main loop decides when to reconnect, with exponential
// backoff and jitter (1 s doubling to 2 min, +-50 %), only while Wi-Fi is up, and
// at once (backoff reset) when Wi-Fi comes back. Nothing here ever blocks the
// main loop. Broker acknowledgements of QoS 1 messages (PUBACK) are passed to the
// main loop too, so the sync manager knows what the broker really has.

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <mqtt_client.h>

#include <atomic>

#include "../sync/SyncCore.h"

namespace sc {

class MqttService {
 public:
  struct Message {
    char topic[128];
    char payload[256];  // commands and settings patches from Home Assistant
  };

  struct Broker {
    const char* uri;  // mqtts://host:port (always for the cloud) or mqtt://host:port
    const char* clientId;
    const char* user;
    const char* password;
    const char* willTopic;  // receives "offline" (retained) when the connection drops
    uint16_t keepaliveS;
    // mqtts only: the authority that signed the broker's certificate (must stay
    // valid), or nullptr for the public ones.
    const char* serverCa;
  };
  bool begin(const Broker& broker);
  void start();  // call when the network is up; safe to call again
  // Main loop: drives reconnection (backoff with jitter) while Wi-Fi is up.
  void loop(uint32_t nowMs, bool wifiUp);
  bool configured() const { return client_ != nullptr; }
  bool connected() const { return connected_.load(); }
  bool refused() const { return refused_.load(); }  // wrong or withdrawn login
  bool takeConnectedEvent() { return connectedEvent_.exchange(false); }
  bool receive(Message& out);

  bool publish(const char* topic, const char* payload, bool retain, int qos = 0);
  // Like publish(), but returns the message id (> 0 for QoS 1) or -1.
  int publishId(const char* topic, const char* payload, bool retain, int qos);
  // Message ids the broker acknowledged (QoS 1), oldest first.
  bool takeAck(int& msgId);
  uint32_t reconnectAttempts() const { return backoff_.attempts(); }
  bool subscribe(const char* topic, int qos = 0);
  // Bytes waiting to be sent (used to pace the discovery messages).
  int outboxBytes() const;
  const char* stateName() const;

 private:
  static void onEvent(void* arg, esp_event_base_t base, int32_t id, void* data);
  void handle(esp_mqtt_event_handle_t e);

  esp_mqtt_client_handle_t client_ = nullptr;
  QueueHandle_t inbox_ = nullptr;
  QueueHandle_t acks_ = nullptr;
  Backoff backoff_{1000, 120000};
  bool waiting_ = false;       // disconnected, a reconnect is scheduled
  uint32_t reconnectAtMs_ = 0;
  bool wifiWasUp_ = false;
  std::atomic<bool> disconnectedEvent_{false};
  bool started_ = false;
  std::atomic<bool> connected_{false};
  std::atomic<bool> connectedEvent_{false};
  std::atomic<bool> refused_{false};
  std::atomic<uint32_t> dropped_{0};
};

}  // namespace sc
