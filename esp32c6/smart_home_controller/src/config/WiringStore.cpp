#include "WiringStore.h"

#include <Preferences.h>
#include <stddef.h>
#include <string.h>

#include "../core/Log.h"
#include "Defaults.h"

namespace sc {
namespace {

constexpr const char* kTag = "wiring";
constexpr const char* kNamespace = "sc_hw";  // not "sc_cfg": a factory reset clears that one
constexpr const char* kKey = "wiring";

struct Slot {
  Relays relays;  // a light uses `up` only, here and below
  uint8_t upHigh, downHigh;  // not read any more; 1 = on is HIGH, for older firmware
  Buttons buttons;
};

enum Known : uint8_t { kUnknown = 0, kShutter = 1, kLight = 2 };
struct Entry {
  uint8_t known;  // Known
  Slot wiring;
  Relays codeRelays;  // of the constructor at that time
  Buttons codeButtons;
};

constexpr uint8_t kEntries = 24;  // a multiple of 4: no gap before the checksum
static_assert(kEntries >= kMaxDevices, "an entry for every device");
struct Record {
  uint8_t version;
  int8_t resetPin, ledPin, rxPin;
  Entry devices[kEntries];
  uint32_t checksum;  // last: over everything before it
};
constexpr uint8_t kVersion = 3;
static_assert(sizeof(Record) == 4 + 13 * kEntries + 4, "the stored record must not have gaps");

// Firmware 3.4: at most 8 shutters.
struct RecordV2 {
  uint8_t version;
  int8_t resetPin, ledPin, rxPin;
  Entry shutters[8];
  uint32_t checksum;
};
static_assert(sizeof(RecordV2) == 112, "the record of firmware 3.4");

// Firmware 3.3: always two shutters, both known.
struct RecordV1 {
  uint8_t version;
  int8_t resetPin, ledPin, rxPin;
  Slot shutters[2];
  uint8_t reserved[2];
  uint32_t checksum;
};
static_assert(sizeof(RecordV1) == 24, "the record of firmware 3.3");

template <typename R>
uint32_t checksumOf(const R& r) {  // FNV-1a
  uint32_t h = 2166136261u;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&r);
  for (size_t i = 0; i < offsetof(R, checksum); ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

template <typename R>
bool readAs(Preferences& prefs, R& r, uint8_t version) {
  return prefs.getBytesLength(kKey) == sizeof(r) && prefs.getBytes(kKey, &r, sizeof(r)) == sizeof(r) &&
         r.version == version && r.checksum == checksumOf(r);
}

Record recordOf(const AppConfig& c) {
  Record r;
  memset(&r, 0, sizeof(r));
  r.version = kVersion;
  r.resetPin = c.device.resetPin;
  r.ledPin = c.led.pin;
#if SC_REMOTES
  r.rxPin = c.rf.rxPin;
#else
  r.rxPin = kFactoryRxPin;
#endif
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
#if SC_SHUTTERS
    const ShutterConfig& s = c.shutters[i];
    if (s.present)
      r.devices[i] = {kShutter,
                      {{s.relay.upPin, s.relay.downPin}, 1, 1, s.buttons},
                      s.codeRelays,
                      s.codeButtons};
#endif
#if SC_LIGHTS
    const LightConfig& l = c.lights[i];
    if (l.present)
      r.devices[i] = {kLight,
                      {{l.relayPin, kNoPin}, 1, 0, {l.buttonPin, kNoPin, kNoPin}},
                      {l.codeRelay.pin, kNoPin},
                      {l.codeButton.pin, kNoPin, kNoPin}};
#endif
  }
  r.checksum = checksumOf(r);
  return r;
}

// An empty record with the pins of the board from an older one.
template <typename R>
void upgrade(const R& old, Record& r) {
  memset(&r, 0, sizeof(r));
  r.version = kVersion;
  r.resetPin = old.resetPin;
  r.ledPin = old.ledPin;
  r.rxPin = old.rxPin;
}

bool read(Record& r) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return false;
  bool ok = readAs(prefs, r, kVersion);
  RecordV2 v2;
  RecordV1 v1;
  if (!ok && readAs(prefs, v2, 2)) {
    upgrade(v2, r);
    memcpy(r.devices, v2.shutters, sizeof(v2.shutters));  // `known` was 0 or 1: a shutter
    r.checksum = checksumOf(r);
    ok = true;
  } else if (!ok && readAs(prefs, v1, 1)) {
    upgrade(v1, r);
#if SC_SHUTTERS
    for (uint8_t i = 0; i < 2; ++i) {
      r.devices[i].known = kShutter;
      r.devices[i].wiring = v1.shutters[i];
      WiringStore::pinsBefore34(i, r.devices[i].codeRelays, r.devices[i].codeButtons);
    }
#endif
    r.checksum = checksumOf(r);
    ok = true;
  }
  prefs.end();
  return ok;
}

}  // namespace

#if SC_SHUTTERS
bool WiringStore::pinsBefore34(uint8_t index, Relays& relays, Buttons& buttons) {
  if (index > 1) return false;
  relays = index == 0 ? Relays{0, 1} : Relays{10, 11};
  buttons = index == 0 ? Buttons{18, 19, 20} : Buttons{21, 22, 23};
  return true;
}

#endif
DeviceMask WiringStore::load(AppConfig& cfg) {
  Record r;
  if (!read(r)) return 0;
  cfg.device.resetPin = r.resetPin;
  cfg.led.pin = r.ledPin;
#if SC_REMOTES
  cfg.rf.rxPin = r.rxPin;
#endif
  DeviceMask known = 0;
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const Entry& stored = r.devices[i];
#if SC_LIGHTS
    LightConfig& l = cfg.lights[i];
    if (l.present && stored.known == kLight) {
      if (stored.codeButtons.up == l.codeButton.pin) l.buttonPin = stored.wiring.buttons.up;
      if (stored.codeRelays.up == l.codeRelay.pin) {
        l.relayPin = stored.wiring.relays.up;
        known |= DeviceMask{1} << i;
      }
    }
#endif
#if SC_SHUTTERS
    ShutterConfig& s = cfg.shutters[i];
    if (!s.present || stored.known != kShutter) continue;
    if (stored.codeButtons == s.codeButtons) s.buttons = stored.wiring.buttons;
    if (stored.codeRelays == s.codeRelays) {
      s.relay.upPin = stored.wiring.relays.up;
      s.relay.downPin = stored.wiring.relays.down;
      known |= DeviceMask{1} << i;
    }
#endif
  }
  return known;
}

bool WiringStore::save(const AppConfig& cfg) {
  const Record r = recordOf(cfg);
  Record old;
  if (read(old) && !memcmp(&old, &r, sizeof(r))) return true;
  Preferences prefs;
  bool ok = prefs.begin(kNamespace, false);
  if (ok) {
    ok = prefs.putBytes(kKey, &r, sizeof(r)) == sizeof(r);
    prefs.end();
  }
  if (ok) SC_LOGI(kTag, "Pins saved separately");
  else SC_LOGE(kTag, "Saving the second copy of the pins failed");
  return ok;
}

void WiringStore::copy(const AppConfig& from, AppConfig& to, DeviceMask devices, bool board) {
  if (board) {
    to.device.resetPin = from.device.resetPin;
    to.led.pin = from.led.pin;
#if SC_REMOTES
    to.rf.rxPin = from.rf.rxPin;
#endif
  }
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!(devices >> i & 1)) continue;
#if SC_SHUTTERS
    const uint16_t dead = to.shutters[i].relay.deadTimeMs;
    to.shutters[i].relay = from.shutters[i].relay;
    to.shutters[i].relay.deadTimeMs = dead;
    to.shutters[i].buttons = from.shutters[i].buttons;
#endif
#if SC_LIGHTS
    to.lights[i].relayPin = from.lights[i].relayPin;
    to.lights[i].buttonPin = from.lights[i].buttonPin;
#endif
  }
}

}  // namespace sc
