#pragma once
// What one device (one "channel" of the board) shows to the outside: the app at
// home, the cloud, the serial console. Every kind of device fills in the same
// structure, so none of these has to know what is behind it.

#include <ArduinoJson.h>
#include <stdint.h>

#include "../core/Types.h"

namespace sc {

enum class Capability : uint8_t {
  Cover,  // shutter, blind, curtain: open / close / stop / position
  OnOff,  // light: on / off
};

enum class ChannelMotion : int8_t { Closing = -1, Idle = 0, Opening = 1 };

struct ChannelState {
  Capability capability;
  const char* name;
  uint32_t revision;  // changes with every visible change of this channel
  CommandSource lastSource;  // origin of the last accepted command

#if SC_SHUTTERS
  // Cover
  float position;          // 0 = closed .. 100 = open
  bool positionEstimated;  // true when computed from travel times, not measured
  bool positionKnown;      // false: `position` is only a placeholder (power cut while moving, new board)
  ChannelMotion motion;
  bool hasTarget;
  float target;            // where a running move ends (only when hasTarget)
  const char* stateName;   // opening / closing / open / closed / stopped
#endif

#if SC_LIGHTS
  // OnOff
  bool on;
#endif
};

const char* toString(Capability c);
// The name of this kind in the MQTT topics: "shutter" (shutterN/set) or "light" (lightN/set).
const char* topicOf(Capability c);
// Its list in the settings: "shutters" or "lights".
const char* settingsListOf(Capability c);

// {"ch":1,"name":"Salon","cap":"cover","state":"open","position":100,...}: the same
// for the app at home and for the cloud.
void channelToJson(uint8_t number, const ChannelState& st, JsonObject out);

}  // namespace sc
