#pragma once

#include "Config.h"

namespace sc {

// Factory configuration (used on first boot and after a factory reset).
void makeDefaultConfig(AppConfig& cfg);
#if SC_SHUTTERS
// Factory values of the shutter at `index`, with the pins from its constructor.
void makeDefaultShutter(ShutterConfig& s, uint8_t index, const Relays& relays, const Buttons& buttons);
#endif
#if SC_LIGHTS
// Factory values of the light at `index`, with the pins from its constructor.
void makeDefaultLight(LightConfig& l, uint8_t index, const Relay& relay, const Button& button);
#endif
// The GPIO of the 433 MHz receiver. A firmware without it writes this one to the second copy
// of the pins (WiringStore), so a later one with it finds its receiver.
constexpr int8_t kFactoryRxPin = 2;
// Hostname / IDs derived from the chip's MAC address.
void defaultHostname(char* out, size_t cap);
void deviceUid(char* out, size_t cap);  // 12 hex digits, stable for Home Assistant unique IDs

}  // namespace sc
