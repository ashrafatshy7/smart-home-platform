#pragma once
// The connection to the owner's account in the cloud:
//
//   phone --https--> server <--mqtts--> broker <--mqtts--> this device
//
//  * Joining an account: the app, connected to the device at home, asks the server
//    for a one-time token and hands it over (LocalApi, op "cloud_bind"). The device
//    itself then calls the server over https with that token and its own secret, and
//    gets its own access to the broker, which only covers its own topics.
//  * After that it keeps one encrypted MQTT connection open. It accepts nothing
//    there but commands for its shutters and lights: no settings, no restart, no learning.
//  * SyncManager publishes the state on the same connection.
//
// The https call runs in a task of its own; everything else in the main loop.

#include <Arduino.h>
#include <ArduinoJson.h>

#include <atomic>

#include "../config/Config.h"
#include "../net/MqttService.h"
#include "CloudProtocol.h"

namespace sc {

class DeviceIdentity;
class SyncManager;

class CloudLink {
 public:
  struct Context {
    const AppConfig* cfg;
    const DeviceIdentity* identity;
    SyncManager* sync;
  };

  void begin(const Context& ctx);
  void loop(uint32_t nowMs, bool wifiUp);

  // Starts joining the account the token belongs to. False when it cannot start
  // (`error` says why); the result follows in toJson().
  bool bind(const char* token, const char*& error);
  // Factory reset: forgets the account. The owner still has to remove the device in the app.
  void erase();

  MqttService& mqtt() { return mqtt_; }
  const char* baseTopic() const { return account_.baseTopic; }
  bool joined() const { return account_.valid(); }
  // {"state":"none|joining|joined|failed|refused","connected":bool,"error":"..."}
  void toJson(JsonObject out) const;
  uint32_t revision() const { return revision_; }  // changes with toJson()
  const char* stateName() const;
  const char* lastError() const { return error_; }

 private:
  struct Job;
  static void task(void* arg);
  void finish();
  bool connect();
  void announce();
  void handle(const MqttService::Message& m);
  bool load();
  bool save(const CloudAccount& a);

  Context ctx_{};
  MqttService mqtt_;
  CloudAccount account_{};
  char error_[cloud::kErrorLen] = {};  // why the last attempt failed, empty otherwise
  Job* job_ = nullptr;                 // the running https call
  uint32_t revision_ = 0;
  const char* lastState_ = "";
  bool lastConnected_ = false;
  bool announceDue_ = false;  // connected, not yet reported as online
};

}  // namespace sc
