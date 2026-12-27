#pragma once
// The settings as Home Assistant entities (MQTT discovery).
//
// Each entry maps one field of the JSON settings (ConfigStore) to a number,
// switch, select or text entity, or names a button command. Home Assistant reads
// the values from <base>/settings and sends a JSON merge patch to
// <base>/settings/set, so the firmware has one code path for every setting.
// Entries marked `advanced` (GPIO pins, RF timing, raw remote codes) are created
// disabled; enable them on the device page in Home Assistant when needed.

#include <stddef.h>
#include <stdint.h>

#include "../../Features.h"

namespace sc {
namespace ha {

enum class Kind : uint8_t { Number, Switch, Select, Text, Button };

struct Entity {
  Kind kind;
  const char* id;    // unique id suffix ("s<N>_" is prepended for a shutter, "l<N>_" for a light)
  const char* name;  // shown in Home Assistant (after the name of the shutter or light)
  const char* path;  // dotted path in the settings JSON; Button: the <base>/cmd payload ("%u" = shutter number)
  float min, max, step;
  const char* unit;
  const char* extra;  // Select: options separated by '|'; Text: regular expression
  const char* icon;
  bool advanced;  // created disabled
  bool password;  // Text: masked input
};

#if SC_SHUTTERS
// Settings of one shutter: under shutters[N] in the JSON.
const Entity* shutterEntities(size_t& count);
#endif
#if SC_LIGHTS
// Settings of one light: under lights[N] in the JSON.
const Entity* lightEntities(size_t& count);
#endif
// Settings of the whole controller: at the JSON root.
const Entity* deviceEntities(size_t& count);

// Entities of earlier firmware versions. Their discovery topics are cleared so
// Home Assistant removes them.
struct Retired {
  const char* component;
  const char* id;
  char list;  // 's' / 'l': "s<N>_" / "l<N>_" is prepended, once for every number; 0: neither
};
const Retired* retiredEntities(size_t& count);

}  // namespace ha
}  // namespace sc
