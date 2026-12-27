#include "Channel.h"

namespace sc {
namespace {

const char* motionName(ChannelMotion m) {
  return m == ChannelMotion::Opening ? "opening" : m == ChannelMotion::Closing ? "closing" : "idle";
}

}  // namespace

const char* toString(Capability c) {
  switch (c) {
    case Capability::Cover: return "cover";
    case Capability::OnOff: return "onoff";
  }
  return "?";
}

const char* topicOf(Capability c) { return c == Capability::OnOff ? "light" : "shutter"; }

void channelToJson(uint8_t number, const ChannelState& st, JsonObject out) {
  out["ch"] = number;
  out["name"] = st.name;
  out["cap"] = toString(st.capability);
  if (st.capability == Capability::Cover) {
    out["state"] = st.stateName;
    out["position"] = static_cast<int>(st.position + 0.5f);
    out["estimated"] = st.positionEstimated;
    out["positionKnown"] = st.positionKnown;
    out["motion"] = motionName(st.motion);
    if (st.hasTarget) out["target"] = static_cast<int>(st.target + 0.5f);
  } else {
    out["on"] = st.on;
  }
  out["source"] = toString(st.lastSource);
}

}  // namespace sc
