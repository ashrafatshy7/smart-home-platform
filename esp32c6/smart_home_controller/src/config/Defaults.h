#pragma once

#include "Config.h"

namespace sc {

// Factory configuration (used on first boot and after a factory reset).
void makeDefaultConfig(AppConfig& cfg);
// Factory values of the shutter at `index`, with the pins from its constructor.
void makeDefaultShutter(ShutterConfig& s, uint8_t index, const Relays& relays, const Buttons& buttons);
// The same for the light at `index`.
void makeDefaultLight(LightConfig& l, uint8_t index, const Relay& relay, const Button& button);
// Hostname / IDs derived from the chip's MAC address.
void defaultHostname(char* out, size_t cap);
void deviceUid(char* out, size_t cap);  // 12 hex digits, stable for Home Assistant unique IDs

}  // namespace sc
