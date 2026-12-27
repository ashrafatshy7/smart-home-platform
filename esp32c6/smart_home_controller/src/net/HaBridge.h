#pragma once
// Development build only (core/Build.h).
// Home Assistant over MQTT: the shutters and lights, all settings (see HaEntities.h),
// remote learning and diagnostics.
//
// Only what is compiled (Features.h) has topics and entities.
//
// Topics (<base> = mqtt.base_topic, N = number of the device in the sketch):
//   <base>/status                 online / offline (retained, last will)
//   <base>/shutterN/state         opening / closing / open / closed / stopped (retained)
//   <base>/shutterN/position      0..100, 100 = open (retained)
//   <base>/shutterN/set           OPEN / CLOSE / STOP              (command)
//                                 or (3.0) JSON {"action":"open|close|stop|position",
//                                 "position":0..100,"id":"<unique>"}: a repeated id is
//                                 ignored (duplicate protection)
//   <base>/shutterN/set_position  0..100                           (command)
//   <base>/lightN/state           ON / OFF (retained)
//   <base>/lightN/set             ON / OFF                         (command)
//                                 or JSON {"action":"on|off","id":"<unique>"}
//   <base>/settings               all settings as JSON, passwords masked (retained)
//   <base>/settings/set           JSON merge patch                 (command)
//   <base>/learn                  remote learning progress (retained)
//   <base>/diag                   {"rssi":..,"uptime_s":..,"ip":..} (retained)
//   <base>/rf/last                last remote code heard (JSON)
//   <base>/cmd                    restart | setup | learn N up|stop|down | learn cancel | calibrate N 0..100

#include <Arduino.h>
#include <ArduinoJson.h>

#include <functional>

#include "../config/Config.h"
#include "HaEntities.h"
#include "MqttService.h"

namespace sc {

class ConfigStore;
class Device;
class WifiService;
#if SC_REMOTES
class RemoteControl;
class RfReceiver;
#endif

class HaBridge {
 public:
  // Receives settings patches from Home Assistant. When a patch is not applied,
  // call settingsRejected() so Home Assistant shows the stored values again.
  using PatchHandler = std::function<void(JsonVariantConst patch)>;

  void begin(const AppConfig& cfg, const ConfigStore& store, MqttService& mqtt, WifiService& wifi, PatchHandler onPatch);
#if SC_REMOTES
  void setRemotes(RemoteControl& remotes, RfReceiver& rx) {
    remotes_ = &remotes;
    rx_ = &rx;
  }
#endif
  void loop(uint32_t nowMs);
  void settingsRejected() { settingsDirty_ = true; }
  // Returns true when a command id was already executed (SyncManager::duplicate).
  using DuplicateFn = std::function<bool(const char* id, uint32_t nowMs)>;
  void setDuplicateCheck(DuplicateFn fn) { duplicate_ = std::move(fn); }

 private:
  void announce(uint32_t nowMs);
  bool publishDiscoveryItem(uint16_t n);  // false when n is past the last item
  void clearDiscovery(const char* component, const char* id);
#if SC_SHUTTERS
  void publishCover(uint8_t i);
#endif
#if SC_LIGHTS
  void publishLight(uint8_t i);
#endif
  void publishSetting(const ha::Entity& e, const char* list, uint8_t index);
  void publishFixed(uint8_t which);
  bool publishState(const Device& d);
#if SC_SHUTTERS
  bool publishShutter(uint8_t i);
#endif
  void handleJsonCommand(Device& d, const MqttService::Message& m);
  void publishSettings();
#if SC_REMOTES
  void publishLearn();
#endif
  void publishDiag(uint32_t nowMs);
#if SC_REMOTES
  void publishLastRf();
#endif
  void handle(const MqttService::Message& m);
  void handleCommand(const char* payload);

  void topic(char* out, size_t cap, const char* suffix) const;
  void startEntity(JsonDocument& doc, const char* id, const char* name) const;
  void sendDiscovery(const char* component, const char* id, const JsonDocument& doc);

  const AppConfig* cfg_ = nullptr;
  const ConfigStore* store_ = nullptr;
  MqttService* mqtt_ = nullptr;
  WifiService* wifi_ = nullptr;
#if SC_REMOTES
  RemoteControl* remotes_ = nullptr;
  RfReceiver* rx_ = nullptr;
  uint32_t learnRevision_ = 0;
  uint32_t rfRevision_ = 0;
#endif
  PatchHandler onPatch_;
  DuplicateFn duplicate_;
  char uid_[16] = {};

  uint16_t discoveryNext_ = 0;
  bool discoveryPending_ = false;
  uint32_t published_[kMaxDevices] = {};  // by Device::index(), as the next two
  uint32_t lastPublishMs_[kMaxDevices] = {};
  bool lastMoving_[kMaxDevices] = {};
  uint32_t settingsRevision_ = 0;
  bool settingsDirty_ = false;
  uint32_t lastDiagMs_ = 0;
};

}  // namespace sc
