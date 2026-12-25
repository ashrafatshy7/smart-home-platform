#pragma once
// A shutter command as JSON, as it arrives over MQTT (cloud and Home Assistant):
//   {"action":"open|close|stop|position","position":0..100,"id":"<unique>"}

#include <stddef.h>

#include "../core/Types.h"

namespace sc {

struct JsonCommand {
  ShutterAction action;
  float position;  // only for SetPosition
  char id[37];     // a UUID, or empty: used to ignore a repeated command
};

// Returns false when it is not a complete, sensible command.
bool parseJsonCommand(const char* json, JsonCommand& out);

}  // namespace sc
