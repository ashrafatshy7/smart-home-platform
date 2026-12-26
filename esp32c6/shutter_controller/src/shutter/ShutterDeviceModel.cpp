#include "ShutterDeviceModel.h"

#include "../identity/SetupCode.h"

namespace sc {

const char* ShutterDeviceModel::deviceType() const { return kDeviceType; }

bool ShutterDeviceModel::channel(uint8_t index, ChannelState& out) const {
  if (index >= channelCount()) return false;
  const Shutter& s = c_.shutter(index);
  out = ChannelState{};
  out.capability = Capability::Cover;
  out.name = s.config().name;
  out.revision = s.revision();
  out.lastSource = c_.lastSource(index);
  out.position = s.position();
  out.positionEstimated = true;  // computed from the travel times; there is no position sensor
  out.positionKnown = s.positionKnown();
  switch (s.motion()) {
    case Shutter::Motion::Opening: out.motion = ChannelMotion::Opening; break;
    case Shutter::Motion::Closing: out.motion = ChannelMotion::Closing; break;
    default: out.motion = ChannelMotion::Idle; break;
  }
  out.hasTarget = s.hasTarget();
  out.target = s.target();
  out.stateName = s.stateName();
  out.on = false;
  return true;
}

}  // namespace sc
