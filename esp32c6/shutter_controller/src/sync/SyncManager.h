#pragma once
// The device is the single source of truth for its state; this keeps the cloud
// (and in the development build also Home Assistant) in step with it, whatever
// changed the state (the app, MQTT, a wall button, the RF remote...).
//
//  * <base>/state (retained, QoS 1): the complete state of every channel with a
//    revision that only grows (SyncCore.h). Published at once on a change (while
//    moving at most every mqtt.position_report_ms), and again in full after every
//    (re)connection: after a restart, a Wi-Fi outage, a router restart or a broker
//    restart the broker gets the *latest* state, never a replay of what happened
//    offline.
//  * The broker's acknowledgement (PUBACK) of that message tells whether it has
//    the latest state: cloudSync() = synced / pending / disconnected / off. The app
//    reads it over its local session (net.cloud); nothing is written to flash.
//
// Payload: {"rev":<n>,"device":"C6-..","type":"dual_shutter","fw":"3.0.0",
//           "channels":[{"ch":1,"name":"Salon","cap":"cover","state":"open","position":100,
//           "estimated":true,"motion":"idle","target":40,"source":"app"}]}
// The name travels with the state, so every phone of the account shows the same one.

#include <Arduino.h>

#include "../config/Config.h"
#include "../device/DeviceModel.h"
#include "../net/MqttService.h"
#include "SyncCore.h"

namespace sc {

class SyncManager {
 public:
  void begin(const AppConfig& cfg, DeviceModel& model, const char* deviceId);
  // A connection that gets the state. The first one is the cloud. Both arguments
  // must stay valid; the base topic may still be empty (not connected then).
  void addLink(MqttService& mqtt, const char* baseTopic);
  void loop(uint32_t nowMs);

  uint64_t revision() const { return rev_.value(); }
  CloudSync cloudSync() const;
  // Duplicate command protection for commands that carry an id.
  bool duplicate(const char* commandId, uint32_t nowMs) { return recent_.seen(commandId, nowMs); }

 private:
  struct Link {
    MqttService* mqtt;
    const char* baseTopic;
    bool wasConnected;
    bool dirty;  // the latest revision is not published yet
    bool moving;
    uint64_t publishedRev;  // revision of the message in flight
    int publishedMsgId;
    uint64_t ackedRev;  // the broker has this revision
    uint32_t lastPublishMs;
  };
  void serve(Link& l, bool moving, uint32_t nowMs);
  bool publishState(Link& l);
  void saveBoot();
  bool bootSaved_ = true;
  uint32_t bootRetryAtMs_ = 0;
  uint32_t namesHash() const;

  const AppConfig* cfg_ = nullptr;
  DeviceModel* model_ = nullptr;
  const char* deviceId_ = "";
  StateRevision rev_;
  RecentIds recent_;
  static constexpr uint8_t kMaxChannels = 8;
  uint32_t seen_[kMaxChannels] = {};
  uint32_t namesSeen_ = 0;
  static constexpr uint8_t kMaxLinks = 2;
  Link links_[kMaxLinks] = {};
  uint8_t linkCount_ = 0;
};

}  // namespace sc
