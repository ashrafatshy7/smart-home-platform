#pragma once
// Loads, validates, patches and stores the configuration (JSON in NVS).
//
// The JSON form is the user-facing format: Home Assistant entities, the setup
// page and the serial "set" command all send patches, which are merged into the
// current configuration, so {"shutters":[{"travel_up_s":24.5}]} changes only
// that one value.

#include <Arduino.h>
#include <ArduinoJson.h>

#include "Config.h"

namespace sc {

class ConfigStore {
 public:
  static constexpr const char* kSecretMask = "********";

  // Loads the stored configuration on top of the factory defaults. Returns false
  // when nothing usable was stored (defaults or a partial fallback are used then).
  bool load(AppConfig& cfg);
  // Whether the pins and the relay polarity of the device at `index` are known (stored,
  // or confirmed). When they are not, its relays must not be driven (see WiringStore.h).
  bool wiringKnown(uint8_t index) const { return wiringKnown_ >> index & 1; }
  DeviceMask wiringKnownMask() const { return wiringKnown_; }
  // The user says the wiring in cfg is right, for every device.
  bool confirmWiring(const AppConfig& cfg);
  bool save(const AppConfig& cfg);
  void erase();  // keeps the pins and the relay polarity (WiringStore)

  // Merges `patch` into cfg, validates and stores the result. cfg is unchanged
  // when the patch is rejected. `errors` / `warnings` are human readable, one per line.
  bool applyPatch(AppConfig& cfg, JsonVariantConst patch, String& errors, String& warnings);

  // Shutters are a list by number, and so are lights; a number that is not one of them is
  // an empty object. The order of the devices is not in the settings (see Device.h).
  // Secrets are replaced by kSecretMask when maskSecrets is set. A patch that
  // contains kSecretMask keeps the stored secret.
  static void toJson(const AppConfig& cfg, JsonObject out, bool maskSecrets);
  // Reads the keys present in `in`; missing keys keep their current value.
  static void fromJson(JsonObjectConst in, AppConfig& cfg, String& errors);
  static bool validate(const AppConfig& cfg, String& errors, String& warnings);

  // Copies the settings that take effect without a restart (names, travel times, remote
  // codes, button timing, LED brightness...).
  static void copyLiveSettings(const AppConfig& from, AppConfig& to);
  // True when going from `before` to `after` changes anything that is only read
  // at startup (pins, Wi-Fi, MQTT...).
  static bool restartNeeded(const AppConfig& before, const AppConfig& after);

  // Changes on every successful save (Home Assistant republishes the settings).
  uint32_t revision() const { return revision_; }
  bool lastLoadOk() const { return lastLoadOk_; }
  const String& loadMessages() const { return loadMessages_; }

 private:
  bool loadStored(AppConfig& cfg);
  bool saveJson(const AppConfig& cfg);
  bool saveConfirmed(const AppConfig& cfg, DeviceMask known);

  DeviceMask wiringKnown_ = 0;
  bool lastLoadOk_ = false;
  String loadMessages_;
  uint32_t revision_ = 0;
};

}  // namespace sc
