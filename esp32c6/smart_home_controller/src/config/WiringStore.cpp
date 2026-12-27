#include "WiringStore.h"

#include <Preferences.h>
#include <stddef.h>
#include <string.h>

#include "../core/Log.h"

namespace sc {
namespace {

constexpr const char* kTag = "wiring";
constexpr const char* kNamespace = "sc_hw";  // not "sc_cfg": a factory reset clears that one
constexpr const char* kKey = "wiring";

struct Slot {
  Relays relays;  // a light uses `up` only, here and below
  uint8_t upActiveHigh, downActiveHigh;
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

Record recordOf(const AppConfig& c, DeviceMask known) {
  Record r;
  memset(&r, 0, sizeof(r));
  r.version = kVersion;
  r.resetPin = c.device.resetPin;
  r.ledPin = c.led.pin;
  r.rxPin = c.rf.rxPin;
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!(known >> i & 1)) continue;
    const ShutterConfig& s = c.shutters[i];
    const LightConfig& l = c.lights[i];
    if (s.present)
      r.devices[i] = {kShutter,
                      {{s.relay.upPin, s.relay.downPin}, s.relay.upActiveHigh, s.relay.downActiveHigh, s.buttons},
                      s.codeRelays,
                      s.codeButtons};
    else if (l.present)
      r.devices[i] = {kLight,
                      {{l.relayPin, kNoPin}, l.relayActiveHigh, 0, {l.buttonPin, kNoPin, kNoPin}},
                      {l.codeRelay.pin, kNoPin},
                      {l.codeButton.pin, kNoPin, kNoPin}};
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
    for (uint8_t i = 0; i < 2; ++i) {
      r.devices[i].known = kShutter;
      r.devices[i].wiring = v1.shutters[i];
      WiringStore::pinsBefore34(i, r.devices[i].codeRelays, r.devices[i].codeButtons);
    }
    r.checksum = checksumOf(r);
    ok = true;
  }
  prefs.end();
  return ok;
}

}  // namespace

bool WiringStore::pinsBefore34(uint8_t index, Relays& relays, Buttons& buttons) {
  if (index > 1) return false;
  relays = index == 0 ? Relays{0, 1} : Relays{10, 11};
  buttons = index == 0 ? Buttons{18, 19, 20} : Buttons{21, 22, 23};
  return true;
}

DeviceMask WiringStore::load(AppConfig& cfg) {
  Record r;
  if (!read(r)) return 0;
  cfg.device.resetPin = r.resetPin;
  cfg.led.pin = r.ledPin;
  cfg.rf.rxPin = r.rxPin;
  DeviceMask known = 0;
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    ShutterConfig& s = cfg.shutters[i];
    LightConfig& l = cfg.lights[i];
    const Entry& stored = r.devices[i];
    if (l.present && stored.known == kLight) {
      l.relayActiveHigh = stored.wiring.upActiveHigh != 0;
      if (stored.codeButtons.up == l.codeButton.pin) l.buttonPin = stored.wiring.buttons.up;
      if (stored.codeRelays.up == l.codeRelay.pin) {
        l.relayPin = stored.wiring.relays.up;
        known |= DeviceMask{1} << i;
      }
    }
    if (!s.present || stored.known != kShutter) continue;
    s.relay.upActiveHigh = stored.wiring.upActiveHigh != 0;
    s.relay.downActiveHigh = stored.wiring.downActiveHigh != 0;
    if (stored.codeButtons == s.codeButtons) s.buttons = stored.wiring.buttons;
    if (stored.codeRelays == s.codeRelays) {
      s.relay.upPin = stored.wiring.relays.up;
      s.relay.downPin = stored.wiring.relays.down;
      known |= DeviceMask{1} << i;
    }
  }
  return known;
}

bool WiringStore::save(const AppConfig& cfg, DeviceMask known) {
  const Record r = recordOf(cfg, known);
  Record old;
  if (read(old) && !memcmp(&old, &r, sizeof(r))) return true;
  Preferences prefs;
  bool ok = prefs.begin(kNamespace, false);
  if (ok) {
    ok = prefs.putBytes(kKey, &r, sizeof(r)) == sizeof(r);
    prefs.end();
  }
  if (ok) SC_LOGI(kTag, "Pins and relay polarity saved separately");
  else SC_LOGE(kTag, "Saving the second copy of the pins and relay polarity failed");
  return ok;
}

void WiringStore::copy(const AppConfig& from, AppConfig& to, DeviceMask devices, bool board) {
  if (board) {
    to.device.resetPin = from.device.resetPin;
    to.led.pin = from.led.pin;
    to.rf.rxPin = from.rf.rxPin;
  }
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!(devices >> i & 1)) continue;
    const uint16_t dead = to.shutters[i].relay.deadTimeMs;
    to.shutters[i].relay = from.shutters[i].relay;
    to.shutters[i].relay.deadTimeMs = dead;
    to.shutters[i].buttons = from.shutters[i].buttons;
    to.lights[i].relayPin = from.lights[i].relayPin;
    to.lights[i].relayActiveHigh = from.lights[i].relayActiveHigh;
    to.lights[i].buttonPin = from.lights[i].buttonPin;
  }
}

}  // namespace sc
