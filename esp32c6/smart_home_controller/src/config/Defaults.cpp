#include "Defaults.h"

#include <Arduino.h>
#include <esp_mac.h>
#include <string.h>

#include "../core/Log.h"
#include "../device/Device.h"

namespace sc {
namespace {

void readMac(uint8_t mac[6]) {
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) memset(mac, 0, 6);
}

#if SC_REMOTES
// Remotes captured with rf_frequency_test (see the project README, section 6).
// Remote 1 is assigned to shutter 1 and remote 2 to shutter 2; change it in the
// settings or with "learn" if the shutters are the other way round.
struct FactoryRemote {
  uint32_t id;
  uint16_t channel;
  uint8_t up, upRelease, stop, stopRelease, down, downRelease;
};
constexpr FactoryRemote kFactoryRemotes[] = {
    {0xA31000, 0x0100, 0x43, 0xC3, 0x23, 0x5A, 0x0B, 0x8B},  // remote 1
    {0x530E00, 0x0100, 0x0B, 0x8B, 0x23, 0x5A, 0x43, 0xC3},  // remote 2
};

#endif
}  // namespace

void defaultHostname(char* out, size_t cap) {
  uint8_t mac[6];
  readMac(mac);
  snprintf(out, cap, "smarthome-%02x%02x%02x", mac[3], mac[4], mac[5]);
}

void deviceUid(char* out, size_t cap) {
  uint8_t mac[6];
  readMac(mac);
  snprintf(out, cap, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

#if SC_SHUTTERS
void makeDefaultShutter(ShutterConfig& s, uint8_t index, const Relays& relays, const Buttons& buttons) {
  memset(&s, 0, sizeof(s));
  s.present = true;
  s.codeRelays = relays;
  s.codeButtons = buttons;
  snprintf(s.name, sizeof(s.name), "Shutter %u", static_cast<unsigned>(index + 1));
  s.travelUpMs = 25000;
  s.travelDownMs = 25000;
  s.endOverrunMs = 3000;

#if SC_REMOTES
  RemoteCodes& r = s.rf;
  r.remoteId = 0;
  r.channel = 0;
  r.up = r.upRelease = r.stop = r.stopRelease = r.down = r.downRelease = kNoCode;
  r.listen = true;
  if (index < sizeof(kFactoryRemotes) / sizeof(kFactoryRemotes[0])) {
    const FactoryRemote& f = kFactoryRemotes[index];
    r.remoteId = f.id;
    r.channel = f.channel;
    r.up = f.up;
    r.upRelease = f.upRelease;
    r.stop = f.stop;
    r.stopRelease = f.stopRelease;
    r.down = f.down;
    r.downRelease = f.downRelease;
  }

#endif
  s.relay = RelayConfig{relays.up, relays.down, 500};
  s.buttons = buttons;
}

#endif
#if SC_LIGHTS
void makeDefaultLight(LightConfig& l, uint8_t index, const Relay& relay, const Button& button) {
  memset(&l, 0, sizeof(l));
  l.present = true;
  l.codeRelay = relay;
  l.codeButton = button;
  snprintf(l.name, sizeof(l.name), "Light %u", static_cast<unsigned>(index + 1));
  l.relayPin = relay.pin;
  l.buttonPin = button.pin;
}

#endif
void makeDefaultConfig(AppConfig& c) {
  memset(&c, 0, sizeof(c));

  strlcpy(c.device.name, "Smart Home", sizeof(c.device.name));
  defaultHostname(c.device.hostname, sizeof(c.device.hostname));
  c.device.otaPassword[0] = '\0';
  c.device.logLevel = static_cast<uint8_t>(LogLevel::Info);
  c.device.resetPin = 9;  // the board's BOOT button
  c.device.resetHoldS = 10;

  c.wifi.connectTimeoutS = 30;
  c.wifi.apRetryS = 120;

  c.prov.smartConfigTimeoutS = 60;
  c.prov.softApTimeoutS = 300;
  c.prov.fallbackToSoftAp = true;
  c.prov.softApWhenUnconfigured = true;
  c.prov.pairingWindowS = 600;

  c.mqtt.port = 1883;
  strlcpy(c.mqtt.baseTopic, c.device.hostname, sizeof(c.mqtt.baseTopic));
  strlcpy(c.mqtt.discoveryPrefix, "homeassistant", sizeof(c.mqtt.discoveryPrefix));
  c.mqtt.keepaliveS = 30;
#if SC_SHUTTERS
  c.mqtt.positionReportMs = 1000;
#endif

#if SC_REMOTES
  c.rf.rxPin = kFactoryRxPin;  // the 433 MHz receiver
  c.rf.glitchUs = 100;
  c.rf.pressEndMs = 700;
  c.rf.timing = aok::Timing{0xA3, 5200, 530, 270, 565, 565, 5030};
#endif

  c.buttons.debounceMs = 40;
#if SC_SHUTTERS
  c.buttons.longPressMs = 1500;
  c.buttons.longPressAll = false;
#endif

#ifdef PIN_RGB_LED
  c.led.pin = PIN_RGB_LED;
#else
  c.led.pin = kNoPin;
#endif
  c.led.brightness = 40;

  for (uint8_t i = 0; i < kMaxDevices; ++i) {
#if SC_SHUTTERS
    makeDefaultShutter(c.shutters[i], i, Relays{kNoPin, kNoPin}, Buttons{kNoPin, kNoPin, kNoPin});
    c.shutters[i].present = false;
#endif
#if SC_LIGHTS
    makeDefaultLight(c.lights[i], i, Relay{kNoPin}, Button{kNoPin});
    c.lights[i].present = false;
#endif
  }
  for (const Device* d = Device::first(); d; d = d->next()) d->addDefaults(c);
}

}  // namespace sc
