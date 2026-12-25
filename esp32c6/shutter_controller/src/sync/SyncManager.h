#pragma once
// The device is the single source of truth for its state; this keeps the cloud
// (the existing MQTT broker) in step with it, whatever changed the state (the
// app, MQTT / Home Assistant, a wall button, the RF remote...).
//
//  * <base>/state (retained, QoS 1, new in 3.0, additive): the complete state of
//    every channel with a revision that only grows (SyncCore.h). Published at
//    once on a change (while moving at most every mqtt.position_report_ms), and
//    again in full after every (re)connection: after a restart, a Wi-Fi outage,
//    a router restart or a broker restart the broker gets the *latest* state,
//    never a replay of what happened offline.
//  * The broker's acknowledgement (PUBACK) of that message tells whether the
//    cloud has the latest state: cloudSync() = synced / pending / disconnected /
//    off. The app reads it over its local session (net.cloud, "sync pending");
//    nothing is written to flash for it (no flash wear).
//  * The existing per-shutter topics (<base>/shutterN/state, /position) are
//    still published by HaBridge exactly as before.
//
// Payload: {"rev":<n>,"device":"C6-..","type":"dual_shutter","fw":"3.0.0",
//           "channels":[{"ch":1,"cap":"cover","state":"open","position":100,
//           "estimated":true,"motion":"idle","target":40,"source":"app"}]}

#include <Arduino.h>

#include "../config/Config.h"
#include "../device/DeviceModel.h"
#include "../net/MqttService.h"
#include "SyncCore.h"

namespace sc {

class SyncManager {
 public:
  void begin(const AppConfig& cfg, MqttService& mqtt, DeviceModel& model, const char* deviceId);
  void loop(uint32_t nowMs);

  uint64_t revision() const { return rev_.value(); }
  CloudSync cloudSync() const;
  // Duplicate command protection for commands that carry an id.
  bool duplicate(const char* commandId, uint32_t nowMs) { return recent_.seen(commandId, nowMs); }

 private:
  bool publishState();
  void saveBoot();

  const AppConfig* cfg_ = nullptr;
  MqttService* mqtt_ = nullptr;
  DeviceModel* model_ = nullptr;
  const char* deviceId_ = "";
  StateRevision rev_;
  RecentIds recent_;
  static constexpr uint8_t kMaxChannels = 8;
  uint32_t seen_[kMaxChannels] = {};
  bool moving_ = false;

  bool wasConnected_ = false;
  bool dirty_ = true;          // the latest revision is not published yet
  uint64_t publishedRev_ = 0;  // revision of the message in flight
  int publishedMsgId_ = -1;
  uint64_t ackedRev_ = 0;      // the broker has this revision
  uint32_t lastPublishMs_ = 0;
};

}  // namespace sc
