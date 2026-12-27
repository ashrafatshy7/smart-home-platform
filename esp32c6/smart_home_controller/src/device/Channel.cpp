#include "Channel.h"

namespace sc {
namespace {

#if SC_SHUTTERS
const char* motionName(ChannelMotion m) {
  return m == ChannelMotion::Opening ? "opening" : m == ChannelMotion::Closing ? "closing" : "idle";
}

#endif
}  // namespace

// Only the kinds that are compiled: Features.h has at least one.
const char* toString(Capability c) {
#if SC_SHUTTERS
  if (c == Capability::Cover) return "cover";
#endif
#if SC_LIGHTS
  if (c == Capability::OnOff) return "onoff";
#endif
  return "?";
}

const char* topicOf(Capability c) {
#if SC_SHUTTERS
  if (c == Capability::Cover) return "shutter";
#endif
#if SC_LIGHTS
  if (c == Capability::OnOff) return "light";
#endif
  return "?";
}

const char* settingsListOf(Capability c) {
#if SC_SHUTTERS
  if (c == Capability::Cover) return "shutters";
#endif
#if SC_LIGHTS
  if (c == Capability::OnOff) return "lights";
#endif
  return "?";
}

void channelToJson(uint8_t number, const ChannelState& st, JsonObject out) {
  out["ch"] = number;
  out["name"] = st.name;
  out["cap"] = toString(st.capability);
#if SC_SHUTTERS
  if (st.capability == Capability::Cover) {
    out["state"] = st.stateName;
    out["position"] = static_cast<int>(st.position + 0.5f);
    out["estimated"] = st.positionEstimated;
    out["positionKnown"] = st.positionKnown;
    out["motion"] = motionName(st.motion);
    if (st.hasTarget) out["target"] = static_cast<int>(st.target + 0.5f);
  }
#endif
#if SC_LIGHTS
  if (st.capability == Capability::OnOff) out["on"] = st.on;
#endif
  out["source"] = toString(st.lastSource);
}

}  // namespace sc
