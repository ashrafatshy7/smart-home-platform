#include "Types.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace sc {

const char* toString(CommandSource s) {
  switch (s) {
    case CommandSource::Mqtt: return "mqtt";
    case CommandSource::Web: return "web";
    case CommandSource::Button: return "button";
    case CommandSource::Remote: return "remote";
    case CommandSource::Serial: return "serial";
    case CommandSource::App: return "app";
    case CommandSource::Cloud: return "cloud";
    case CommandSource::Internal: break;
  }
  return "internal";
}

const char* toString(DeviceAction a) {
  switch (a) {
    case DeviceAction::Open: return "open";
    case DeviceAction::Close: return "close";
    case DeviceAction::Stop: return "stop";
    case DeviceAction::SetPosition: return "set_position";
    case DeviceAction::On: return "on";
    case DeviceAction::Off: return "off";
  }
  return "?";
}

#if SC_SHUTTERS
const char* toString(MotorCommand c) {
  switch (c) {
    case MotorCommand::Up: return "up";
    case MotorCommand::Down: return "down";
    case MotorCommand::Stop: return "stop";
  }
  return "?";
}

#endif
bool parseAction(const char* s, DeviceAction& out) {
  if (!s) return false;
#if SC_SHUTTERS
  if (!strcasecmp(s, "open") || !strcasecmp(s, "up")) { out = DeviceAction::Open; return true; }
  if (!strcasecmp(s, "close") || !strcasecmp(s, "down")) { out = DeviceAction::Close; return true; }
  if (!strcasecmp(s, "stop")) { out = DeviceAction::Stop; return true; }
#endif
#if SC_LIGHTS
  if (!strcasecmp(s, "on")) { out = DeviceAction::On; return true; }
  if (!strcasecmp(s, "off")) { out = DeviceAction::Off; return true; }
#endif
  return false;
}

#if SC_SHUTTERS
bool parsePercent(const char* s, float& out) {
  if (!s || !*s || strspn(s, "0123456789.") != strlen(s)) return false;
  char* end = nullptr;
  const float v = strtof(s, &end);
  if (end == s || *end || !(v >= 0.0f && v <= 100.0f)) return false;
  out = v;
  return true;
}

bool parseMotorCommand(const char* s, MotorCommand& out) {
  if (!s) return false;
  if (!strcasecmp(s, "up")) { out = MotorCommand::Up; return true; }
  if (!strcasecmp(s, "down")) { out = MotorCommand::Down; return true; }
  if (!strcasecmp(s, "stop")) { out = MotorCommand::Stop; return true; }
  return false;
}

#endif
}  // namespace sc
