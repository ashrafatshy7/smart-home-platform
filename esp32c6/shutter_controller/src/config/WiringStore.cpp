#include "WiringStore.h"

#include <Preferences.h>
#include <string.h>

#include "../core/Log.h"

namespace sc {
namespace {

constexpr const char* kTag = "wiring";
constexpr const char* kNamespace = "sc_hw";  // not "sc_cfg": a factory reset clears that one
constexpr const char* kKey = "wiring";
constexpr uint8_t kVersion = 1;

struct Record {
  uint8_t version;
  int8_t resetPin, ledPin, rxPin;
  struct {
    int8_t relayUp, relayDown;
    uint8_t upActiveHigh, downActiveHigh;
    int8_t buttonUp, buttonStop, buttonDown;
  } shutters[kShutterCount];
  uint8_t reserved[2];
  uint32_t checksum;  // last: over everything before it
};

uint32_t checksumOf(const Record& r) {  // FNV-1a
  uint32_t h = 2166136261u;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&r);
  for (size_t i = 0; i < offsetof(Record, checksum); ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

Record recordOf(const AppConfig& c) {
  Record r;
  memset(&r, 0, sizeof(r));
  r.version = kVersion;
  r.resetPin = c.device.resetPin;
  r.ledPin = c.led.pin;
  r.rxPin = c.rf.rxPin;
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const ShutterConfig& s = c.shutters[i];
    r.shutters[i] = {s.relay.upPin,   s.relay.downPin,  s.relay.upActiveHigh, s.relay.downActiveHigh,
                     s.buttons.up,    s.buttons.stop,   s.buttons.down};
  }
  r.checksum = checksumOf(r);
  return r;
}

bool read(Record& r) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return false;
  const bool ok = prefs.getBytesLength(kKey) == sizeof(r) && prefs.getBytes(kKey, &r, sizeof(r)) == sizeof(r);
  prefs.end();
  return ok && r.version == kVersion && r.checksum == checksumOf(r);
}

}  // namespace

bool WiringStore::load(AppConfig& cfg) {
  Record r;
  if (!read(r)) return false;
  cfg.device.resetPin = r.resetPin;
  cfg.led.pin = r.ledPin;
  cfg.rf.rxPin = r.rxPin;
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    ShutterConfig& s = cfg.shutters[i];
    s.relay.upPin = r.shutters[i].relayUp;
    s.relay.downPin = r.shutters[i].relayDown;
    s.relay.upActiveHigh = r.shutters[i].upActiveHigh != 0;
    s.relay.downActiveHigh = r.shutters[i].downActiveHigh != 0;
    s.buttons = ShutterButtons{r.shutters[i].buttonUp, r.shutters[i].buttonStop, r.shutters[i].buttonDown};
  }
  return true;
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
  if (ok) SC_LOGI(kTag, "Pins and relay polarity saved separately");
  else SC_LOGE(kTag, "Saving the second copy of the pins and relay polarity failed");
  return ok;
}

void WiringStore::copy(const AppConfig& from, AppConfig& to) {
  to.device.resetPin = from.device.resetPin;
  to.led.pin = from.led.pin;
  to.rf.rxPin = from.rf.rxPin;
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const uint16_t dead = to.shutters[i].relay.deadTimeMs;
    to.shutters[i].relay = from.shutters[i].relay;
    to.shutters[i].relay.deadTimeMs = dead;
    to.shutters[i].buttons = from.shutters[i].buttons;
  }
}

}  // namespace sc
