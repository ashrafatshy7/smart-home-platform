#pragma once
// What the MQTT state sync (SyncManager) sees of a product: a list of channels,
// each with one capability and a state snapshot. Read only: commands go straight
// to the product's central controller (for this product ShutterController, with
// its interlocks and timing), whatever their origin.
//
// A new product (light switch, socket, dimmer...) implements DeviceModel for its
// own controller and reuses SyncManager, provisioning and storage unchanged.
// Pure C++ (no Arduino dependency).

#include <stdint.h>

#include "../core/Types.h"

namespace sc {

enum class Capability : uint8_t {
  Cover,  // shutter, blind, curtain: open / close / stop / position
  OnOff,  // relay, light, socket
};

enum class ChannelMotion : int8_t { Closing = -1, Idle = 0, Opening = 1 };

struct ChannelState {
  Capability capability;
  const char* name;
  uint32_t revision;  // changes with every visible change of this channel
  CommandSource lastSource;  // origin of the last accepted command

  // Cover
  float position;          // 0 = closed .. 100 = open
  bool positionEstimated;  // true when computed from travel times, not measured
  bool positionKnown;      // false: `position` is only a placeholder (power cut while moving, new board)
  ChannelMotion motion;
  bool hasTarget;
  float target;            // where a running move ends (only when hasTarget)
  const char* stateName;   // opening / closing / open / closed / stopped

  // OnOff
  bool on;
};

const char* toString(Capability c);

class DeviceModel {
 public:
  virtual ~DeviceModel() = default;
  virtual const char* deviceType() const = 0;
  virtual uint8_t channelCount() const = 0;
  // False when `index` does not exist.
  virtual bool channel(uint8_t index, ChannelState& out) const = 0;
};

}  // namespace sc
