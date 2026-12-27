#pragma once
// The complete runtime configuration, of the parts that are compiled (Features.h). Which
// shutters and lights there are and their pins come from the constructors in smart_home_controller.ino, the other factory values from
// Defaults.cpp; everything except the devices themselves can be changed at runtime.
// The Wi-Fi network is set by the mobile
// app (EZ mode / AP mode provisioning) or on the setup page of AP mode
// (192.168.4.1, which also holds the MQTT broker); the device settings are Home
// Assistant entities (HaEntities.cpp) and partly in the app. The serial console
// can change any field.

#include <stddef.h>
#include <stdint.h>

#include "../core/Types.h"
#include "../rf/AokProtocol.h"

namespace sc {

constexpr size_t kDeviceNameSize = 32;  // the name of a shutter or a light

struct DeviceConfig {
  char name[32];           // Home Assistant device name
  char hostname[32];       // DHCP / mDNS name, also the setup access point name
  char otaPassword[64];    // network firmware upload (Arduino IDE); empty = no password
  uint8_t logLevel;        // LogLevel
  int8_t resetPin;         // hold this button (to GND) for resetHoldS seconds = factory reset; -1 = off
  uint8_t resetHoldS;
};

struct WifiConfig {
  char ssid[33];
  char password[65];
  char apPassword[65];       // AP mode password override; empty = the device's own password (label)
  uint16_t connectTimeoutS;  // one connection attempt to the saved network
  uint16_t apRetryS;         // longest wait between reconnection attempts (exponential backoff)
};

// Wi-Fi provisioning (STOP gesture, the app): see ProvisioningFsm.h.
struct ProvisioningConfig {
  uint16_t smartConfigTimeoutS;  // EZ mode (ESPTouch V2) listening time
  uint16_t softApTimeoutS;       // AP mode stays open this long
  bool fallbackToSoftAp;         // EZ mode failed: open AP mode by itself
  bool softApWhenUnconfigured;   // no Wi-Fi saved at start: open AP mode by itself
  uint16_t pairingWindowS;       // after provisioning: time for the app to claim the device
};

struct MqttConfig {
  char host[64];
  uint16_t port;
  char user[64];
  char password[64];
  char baseTopic[64];
  char discoveryPrefix[32];    // Home Assistant MQTT discovery
  uint16_t keepaliveS;
#if SC_SHUTTERS
  uint16_t positionReportMs;   // position updates while a shutter moves
#endif
};

#if SC_REMOTES
// The 433 MHz receiver that hears the original remotes.
struct RfConfig {
  int8_t rxPin;          // receiver DATA; -1 = no receiver
  uint16_t glitchUs;     // shorter receiver pulses are treated as interference
  uint16_t pressEndMs;   // quiet time that ends a remote key press
  aok::Timing timing;
};

#endif

struct ButtonsConfig {
  uint16_t debounceMs;
#if SC_SHUTTERS
  uint16_t longPressMs;  // hold time for the "all shutters" action
  bool longPressAll;     // holding a button applies its action to every shutter
#endif
};

struct LedConfig {
  int8_t pin;  // addressable RGB status LED; -1 = off
  uint8_t brightness;
};

#if SC_REMOTES
// The remote that belongs to a shutter. Command bytes are kNoCode when unknown.
struct RemoteCodes {
  uint32_t remoteId;  // 24 bits (frame bytes 1-3)
  uint16_t channel;   // frame bytes 4-5
  int16_t up, upRelease, stop, stopRelease, down, downRelease;
  bool listen;  // the remote's buttons drive this shutter's relays
};

#endif
// The pins of a shutter, as written in its constructor.
struct Relays {
  int8_t up, down;
};
struct Buttons {
  int8_t up, stop, down;  // push buttons to GND; -1 (kNoPin) = none
  Buttons() = default;
  constexpr Buttons(int8_t upPin, int8_t stopPin, int8_t downPin) : up(upPin), stop(stopPin), down(downPin) {}
  // Without a STOP button: UP and DOWN also stop (ButtonManager.h).
  constexpr Buttons(int8_t upPin, int8_t downPin) : Buttons(upPin, kNoPin, downPin) {}
};
inline bool operator==(const Relays& a, const Relays& b) { return a.up == b.up && a.down == b.down; }
inline bool operator==(const Buttons& a, const Buttons& b) { return a.up == b.up && a.stop == b.stop && a.down == b.down; }

#if SC_SHUTTERS
// HIGH switches a relay on, LOW off: every relay module must be high-level triggered.
struct RelayConfig {
  int8_t upPin;
  int8_t downPin;
  uint16_t deadTimeMs;  // both relays off for at least this long before reversing
};

struct ShutterConfig {
  bool present;           // the sketch has a shutter with this number; false: nothing below is used
  Relays codeRelays;      // the pins of its constructor. The pins in use (relay, buttons) are the
  Buttons codeButtons;    // same, unless they were changed in the settings afterwards.
  char name[kDeviceNameSize];
  uint32_t travelUpMs;    // full travel closed -> open   (set in seconds)
  uint32_t travelDownMs;  // full travel open -> closed   (set in seconds)
  uint32_t endOverrunMs;  // relays stay on this long past a computed end position (set in seconds)
#if SC_REMOTES
  RemoteCodes rf;
#endif
  RelayConfig relay;
  Buttons buttons;
};

#endif
// The pins of a light, as written in its constructor.
struct Relay {
  int8_t pin;
};
struct Button {
  int8_t pin;  // push button to GND; -1 (kNoPin) = none
};

#if SC_LIGHTS
struct LightConfig {
  bool present;       // as in ShutterConfig
  Relay codeRelay;    // the pins of its constructor. The pins in use (relayPin, buttonPin) are
  Button codeButton;  // the same, unless they were changed in the settings afterwards.
  char name[kDeviceNameSize];
  int8_t relayPin;
  int8_t buttonPin;
};

#endif
struct AppConfig {
  DeviceConfig device;
  WifiConfig wifi;
  ProvisioningConfig prov;
  MqttConfig mqtt;
#if SC_REMOTES
  RfConfig rf;
#endif
  ButtonsConfig buttons;
  LedConfig led;
  // By number: device 1 is shutters[0] or lights[0], never both.
#if SC_SHUTTERS
  ShutterConfig shutters[kMaxDevices];
#endif
#if SC_LIGHTS
  LightConfig lights[kMaxDevices];
#endif
};

#if SC_REMOTES
inline bool remoteConfigured(const RemoteCodes& r) {
  return r.up != kNoCode || r.stop != kNoCode || r.down != kNoCode;
}

#endif
}  // namespace sc
