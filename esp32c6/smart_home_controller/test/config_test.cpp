// Host test for the configuration: defaults, JSON round trip, patches, secrets,
// validation and storage. Uses the Arduino shim in test/shim.

#include <ArduinoJson.h>
#include <Preferences.h>
#include <stdarg.h>
#include <stdio.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "../src/config/ConfigStore.h"
#include "../src/config/Defaults.h"
#include "../src/core/Log.h"
#include "../src/device/Device.h"
#include "../src/net/HaEntities.h"

using namespace sc;

// ---- host implementation of the logger (the firmware one needs FreeRTOS)
namespace sc {
static bool gQuiet = true;
void Log::begin(Print&) {}
void Log::setLevel(LogLevel) {}
LogLevel Log::level() { return LogLevel::Debug; }
void Log::write(LogLevel, const char* tag, const char* fmt, ...) {
  if (gQuiet) return;
  va_list a;
  va_start(a, fmt);
  printf("    [%s] ", tag);
  vprintf(fmt, a);
  printf("\n");
  va_end(a);
}
void Log::history(String& out) { out = ""; }
}  // namespace sc

uint32_t gNowMs = 0;
int gPin[64];
bool gPinReady[64];

static int gFailures = 0;
#define CHECK(cond)                                            \
  do {                                                         \
    if (!(cond)) {                                             \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                             \
    }                                                          \
  } while (0)

// ---- the constructors in the sketch
struct FakeShutter : Device {
  Relays relays;
  Buttons buttons;
  FakeShutter(uint8_t number, Relays r, Buttons b) : Device(number), relays(r), buttons(b) {}
  Capability capability() const override { return Capability::Cover; }
  void addDefaults(AppConfig& c) const override { makeDefaultShutter(c.shutters[index()], index(), relays, buttons); }
  bool begin(const Context&) override { return true; }
  void loop(uint32_t) override {}
  void state(ChannelState&) const override {}
  bool command(DeviceAction, float, CommandSource) override { return true; }
  void halt(const char*) override {}
  void release() override {}
  void eraseSaved() override {}
};
struct FakeLight : FakeShutter {
  FakeLight(uint8_t number, Relay r, Button b) : FakeShutter(number, {r.pin, kNoPin}, {b.pin, kNoPin, kNoPin}) {}
  Capability capability() const override { return Capability::OnOff; }
  void addDefaults(AppConfig& c) const override {
    makeDefaultLight(c.lights[index()], index(), Relay{relays.up}, Button{buttons.up});
  }
};
struct Line {
  uint8_t number;
  Relays relays;
  Buttons buttons;
  bool isLight = false;
};
static Line light(uint8_t number, int8_t relay, int8_t button = kNoPin) {
  return Line{number, {relay, kNoPin}, {button, kNoPin, kNoPin}, true};
}
static const Line k1{1, {0, 1}, {18, 19, 20}}, k2{2, {10, 11}, {21, 22, 23}}, k3{3, {6, 7}, {3, 4, 5}};
static void sketch(std::vector<Line> lines) {
  static std::vector<std::unique_ptr<Device>> devices;
  devices.clear();
  for (const Line& l : lines) {
    if (l.isLight) devices.emplace_back(new FakeLight(l.number, Relay{l.relays.up}, Button{l.buttons.up}));
    else devices.emplace_back(new FakeShutter(l.number, l.relays, l.buttons));
  }
}
static bool known(const ConfigStore& s) { return s.wiringKnownMask() == 3; }  // of both shutters

static bool patch(ConfigStore& store, AppConfig& cfg, const char* json, String& errors, String& warnings) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    printf("  bad test JSON: %s\n", json);
    return false;
  }
  errors = warnings = "";
  return store.applyPatch(cfg, doc.as<JsonVariantConst>(), errors, warnings);
}

static void testDefaults() {
  printf("Factory defaults are valid\n");
  AppConfig cfg;
  makeDefaultConfig(cfg);
  String e, w;
  CHECK(ConfigStore::validate(cfg, e, w));
  if (e.length()) printf("  errors:\n%s\n", e.c_str());
  printf("  (expected warnings:)\n%s\n", w.c_str());
  CHECK(cfg.rf.rxPin == 2);
  CHECK(cfg.shutters[0].rf.remoteId == 0xA31000);
  CHECK(cfg.shutters[1].rf.up == 0x0B);  // remote 2: 0B is UP
  CHECK(strcmp(cfg.device.hostname, "smarthome-123456") == 0);
}

static void testRoundTrip() {
  printf("toJson -> fromJson round trip\n");
  AppConfig a;
  makeDefaultConfig(a);
  a.shutters[0].travelUpMs = 23300;
  a.shutters[1].rf.downRelease = kNoCode;
  strcpy(a.wifi.password, "pw");
  JsonDocument doc;
  ConfigStore::toJson(a, doc.to<JsonObject>(), false);
  AppConfig b;
  makeDefaultConfig(b);
  b.shutters[0].travelUpMs = 1;
  String e;
  ConfigStore::fromJson(doc.as<JsonObjectConst>(), b, e);
  CHECK(e.length() == 0);
  CHECK(memcmp(&a, &b, sizeof(a)) == 0);

  String text;
  serializeJson(doc["shutters"][0]["travel_up_s"], text);
  CHECK(text == "23.3");
}

static void testPatchSeconds() {
  printf("Patch travel times in seconds, saved and loaded again\n");
  Preferences::store().clear();
  ConfigStore store;
  AppConfig cfg;
  store.load(cfg);
  String e, w;
  CHECK(patch(store, cfg, R"({"shutters":[{"travel_up_s":24.5},{"travel_down_s":"18.2"}]})", e, w));
  CHECK(cfg.shutters[0].travelUpMs == 24500);
  CHECK(cfg.shutters[0].travelDownMs == 25000);  // untouched
  CHECK(cfg.shutters[1].travelDownMs == 18200);

  AppConfig again;
  CHECK(store.load(again));
  CHECK(memcmp(&cfg, &again, sizeof(cfg)) == 0);
}

static void testSecrets() {
  printf("Secrets are masked and kept when the mask is sent back\n");
  Preferences::store().clear();
  ConfigStore store;
  AppConfig cfg;
  store.load(cfg);
  String e, w;
  CHECK(patch(store, cfg, R"({"wifi":{"ssid":"home","password":"secret123"}})", e, w));
  JsonDocument masked;
  ConfigStore::toJson(cfg, masked.to<JsonObject>(), true);
  CHECK(strcmp(masked["wifi"]["password"] | "", ConfigStore::kSecretMask) == 0);
  CHECK(strcmp(masked["mqtt"]["password"] | "", "") == 0);  // empty stays empty
  String text;
  serializeJson(masked, text);
  CHECK(patch(store, cfg, text.c_str(), e, w));
  CHECK(strcmp(cfg.wifi.password, "secret123") == 0);
}

static void testRejected() {
  printf("Invalid patches are rejected and change nothing\n");
  Preferences::store().clear();
  ConfigStore store;
  AppConfig cfg;
  store.load(cfg);
  AppConfig before = cfg;
  String e, w;
  CHECK(!patch(store, cfg, R"({"shutters":[{},{"relay":{"up_pin":18}}]})", e, w));  // button pin of shutter 1
  CHECK(strstr(e.c_str(), "already used by shutters[1].buttons.up") != nullptr);
  CHECK(!patch(store, cfg, R"({"shutters":[{"travel_up_s":0.5}]})", e, w));
  CHECK(strstr(e.c_str(), "travel_up_s must be between") != nullptr);
  CHECK(!patch(store, cfg, R"({"shutters":[{"relay":{"down_pin":-1}}]})", e, w));
  CHECK(strstr(e.c_str(), "up_pin and down_pin are required") != nullptr);
  CHECK(!patch(store, cfg, R"({"shutters":[{"relay":{"up_pin":12}}]})", e, w));
  CHECK(strstr(e.c_str(), "native USB") != nullptr);
  CHECK(!patch(store, cfg, R"({"device":{"hostname":"Bad Name"}})", e, w));
  CHECK(!patch(store, cfg, R"({"mqtt":{"port":70000}})", e, w));
  CHECK(!patch(store, cfg, R"({"shutters":[{"remote":{"up":"XYZ"}}]})", e, w));
  CHECK(memcmp(&before, &cfg, sizeof(cfg)) == 0);
}

static void testShutterList() {
  printf("Only the shutters of the sketch; older stored formats are still read\n");
  Preferences::store().clear();
  ConfigStore store;
  AppConfig cfg;
  store.load(cfg);
  String e, w;
  CHECK(!patch(store, cfg, R"({"shutters":[{},{},{"name":"Garage"}]})", e, w));
  CHECK(strstr(e.c_str(), "there is no shutter 3") != nullptr);
  // A shorter list changes only the shutters it names, the others stay.
  CHECK(patch(store, cfg, R"({"shutters":[{"name":"Kitchen"}]})", e, w));
  CHECK(strcmp(cfg.shutters[0].name, "Kitchen") == 0);
  CHECK(strcmp(cfg.shutters[1].name, "Shutter 2") == 0);
  // What Home Assistant sends for a shutter 2 switch.
  CHECK(patch(store, cfg, R"({"shutters":[{},{"relay":{"up_active_high":false}}]})", e, w));
  CHECK(!cfg.shutters[1].relay.upActiveHigh && cfg.shutters[1].relay.downActiveHigh);
  CHECK(cfg.shutters[0].relay.upActiveHigh && cfg.shutters[0].relay.downActiveHigh);
  CHECK(patch(store, cfg, R"({"rf":{"rx_pin":-1}})", e, w));
  CHECK(cfg.rf.rxPin == kNoPin);

  // Version 1 kept the receivers as a list and the OTA password as admin_password.
  AppConfig old;
  makeDefaultConfig(old);
  JsonDocument v1;
  deserializeJson(v1, R"({"device":{"admin_password":"otapass1"},"rf":{"rx_pins":[3,2],"tx_pin":4},"mqtt":{"enabled":true}})");
  ConfigStore::fromJson(v1.as<JsonObjectConst>(), old, e);
  CHECK(e.length() == 0);
  CHECK(strcmp(old.device.otaPassword, "otapass1") == 0);
  CHECK(old.rf.rxPin == 3);

  // Version 2 had two receivers, a transmitter and a motor driver per shutter: the
  // first receiver is kept, the rest is ignored.
  AppConfig v2cfg;
  makeDefaultConfig(v2cfg);
  JsonDocument v2;
  deserializeJson(v2, R"({"version":2,"rf":{"tx_pin":4,"rx_pin_1":7,"rx_pin_2":3,"tx_repeats":8,"tx_mute_ms":300},)"
                      R"("shutters":[{"driver":"relay","travel_up_s":30},{"driver":"rf"}]})");
  ConfigStore::fromJson(v2.as<JsonObjectConst>(), v2cfg, e);
  CHECK(e.length() == 0);
  CHECK(v2cfg.rf.rxPin == 7);
  CHECK(v2cfg.shutters[0].travelUpMs == 30000);

  // Version 3 had one active_high for both relays of a shutter.
  AppConfig v3cfg;
  makeDefaultConfig(v3cfg);
  JsonDocument v3;
  deserializeJson(v3, R"({"version":3,"shutters":[{"relay":{"active_high":false}},{"relay":{"active_high":true}}]})");
  ConfigStore::fromJson(v3.as<JsonObjectConst>(), v3cfg, e);
  CHECK(e.length() == 0);
  CHECK(!v3cfg.shutters[0].relay.upActiveHigh && !v3cfg.shutters[0].relay.downActiveHigh);
  CHECK(v3cfg.shutters[1].relay.upActiveHigh && v3cfg.shutters[1].relay.downActiveHigh);
}

static void testRestartNeeded() {
  printf("Which changes need a restart\n");
  AppConfig a;
  makeDefaultConfig(a);
  auto after = [&](void (*change)(AppConfig&)) {
    AppConfig b = a;
    change(b);
    return ConfigStore::restartNeeded(a, b);
  };
  CHECK(!after([](AppConfig& c) { c.shutters[1].travelUpMs = 12300; }));
  CHECK(!after([](AppConfig& c) { c.shutters[0].endOverrunMs = 0; }));
  CHECK(!after([](AppConfig& c) { c.shutters[0].relay.deadTimeMs = 900; }));
  CHECK(!after([](AppConfig& c) { c.shutters[0].rf.up = 0x11; }));
  CHECK(!after([](AppConfig& c) { c.buttons.longPressAll = true; }));
  CHECK(!after([](AppConfig& c) { c.led.brightness = 3; }));
  CHECK(!after([](AppConfig& c) { c.device.logLevel = 0; }));
  CHECK(after([](AppConfig& c) { c.shutters[0].relay.upPin = 5; }));
  CHECK(after([](AppConfig& c) { c.shutters[0].relay.upActiveHigh = false; }));
  CHECK(after([](AppConfig& c) { c.shutters[1].relay.downActiveHigh = false; }));
  CHECK(after([](AppConfig& c) { strcpy(c.mqtt.host, "10.0.0.2"); }));
  CHECK(after([](AppConfig& c) { c.rf.rxPin = kNoPin; }));
}

// Every Home Assistant setting must point at a field that fromJson reads: sending
// a value of the wrong type has to produce an error that names that field.
static void testHaEntities() {
  printf("Home Assistant entities match the settings\n");
  sketch({k1, light(3, 6, 7), k2});
  Preferences::store().clear();
  ConfigStore store;
  AppConfig cfg;
  store.load(cfg);
  JsonDocument current;
  ConfigStore::toJson(cfg, current.to<JsonObject>(), true);

  auto check = [&](const ha::Entity& e, int index, const char* list = "shutters") {
    if (e.kind == ha::Kind::Button) return;
    // Build {"shutters":[{},{"relay":{"up_pin":BAD}}]} like the command templates do.
    JsonDocument p;
    JsonVariant node = index < 0 ? p.as<JsonVariant>() : p[list].to<JsonArray>().add<JsonVariant>();
    for (int k = 0; k < index; ++k) node = p[list].as<JsonArray>().add<JsonVariant>();
    JsonVariantConst value = current.as<JsonVariantConst>();
    if (index >= 0) value = value[list][index];
    String path = e.path, full = index < 0 ? String() : String(list) + "[" + (index + 1) + "].";
    full += path;
    int start = 0;
    while (true) {
      int dot = path.indexOf('.', start);
      String key = path.substring(start, dot < 0 ? path.length() : dot);
      value = value[key.c_str()];
      if (dot < 0) {
        if (e.kind == ha::Kind::Text) node[key.c_str()] = 5;
        else if (e.kind == ha::Kind::Switch) node[key.c_str()] = "maybe";
        else node[key.c_str()] = "x";
        break;
      }
      node = node[key.c_str()].to<JsonObject>();
      start = dot + 1;
    }
    if (value.isNull()) printf("  %s is not in the settings JSON\n", full.c_str());
    CHECK(!value.isNull());
    String errors, warnings;
    AppConfig copy = cfg;
    const bool ok = store.applyPatch(copy, p.as<JsonVariantConst>(), errors, warnings);
    const bool named = strstr(errors.c_str(), full.c_str()) != nullptr;
    if (ok || !named) printf("  %s is not read from the settings JSON\n", full.c_str());
    CHECK(!ok && named);
  };
  size_t n;
  const ha::Entity* se = ha::shutterEntities(n);
  for (size_t i = 0; i < n; ++i)
    for (int s = 0; s < 2; ++s) check(se[i], s);
  const ha::Entity* le = ha::lightEntities(n);
  for (size_t i = 0; i < n; ++i) check(le[i], 2, "lights");
  const ha::Entity* de = ha::deviceEntities(n);
  for (size_t i = 0; i < n; ++i) check(de[i], -1);

  // A retired entity id must never be one that is still published.
  size_t retired, shutterCount;
  const ha::Retired* re = ha::retiredEntities(retired);
  se = ha::shutterEntities(shutterCount);
  for (size_t r = 0; r < retired; ++r) {
    const ha::Entity* list = re[r].perShutter ? se : de;
    const size_t count = re[r].perShutter ? shutterCount : n;
    for (size_t i = 0; i < count; ++i) CHECK(strcmp(list[i].id, re[r].id) != 0);
  }
  sketch({k1, k2});
}

static void testCorruptStorage() {
  printf("Corrupt stored data falls back to the defaults\n");
  Preferences::store().clear();
  Preferences p;
  p.begin("sc_cfg");
  p.putBytes("json", "{not json", 9);
  ConfigStore store;
  AppConfig cfg;
  CHECK(!store.load(cfg));
  AppConfig def;
  makeDefaultConfig(def);
  CHECK(memcmp(&cfg, &def, sizeof(cfg)) == 0);
}

static bool shutter1UpLow(const AppConfig& c) {
  return !c.shutters[0].relay.upActiveHigh && c.shutters[0].relay.downActiveHigh && c.shutters[1].relay.upActiveHigh;
}

static void testWiring() {
  printf("Pins and relay polarity survive an update, a factory reset and damaged settings\n");
  // The settings of firmware 3.2.3: polarity set, no second copy, an unrelated name.
  auto oldBoard = [](const char* extra) {
    Preferences::store().clear();
    AppConfig c;
    makeDefaultConfig(c);
    c.shutters[0].relay.upActiveHigh = false;
    JsonDocument d;
    ConfigStore::toJson(c, d.to<JsonObject>(), false);
    JsonDocument more;
    deserializeJson(more, extra);
    for (JsonPairConst kv : more.as<JsonObjectConst>()) d[kv.key()] = kv.value();
    String text;
    serializeJson(d, text);
    Preferences p;
    p.begin("sc_cfg");
    p.putBytes("json", text.c_str(), text.length());
  };
  AppConfig cfg;
  {
    oldBoard("{}");
    ConfigStore s;
    CHECK(s.load(cfg) && known(s) && shutter1UpLow(cfg));  // the update keeps the motors working
    s.erase();  // factory reset
    ConfigStore after;
    CHECK(!after.load(cfg) && known(after) && shutter1UpLow(cfg));
    CHECK(strcmp(cfg.shutters[0].name, "Shutter 1") == 0);
    Preferences p;
    p.begin("sc_cfg");
    p.putBytes("json", "{not json", 9);
    CHECK(!after.load(cfg) && known(after) && shutter1UpLow(cfg));
  }
  {
    // One bad value somewhere else, on the very first start with the new firmware.
    oldBoard(R"({"mqtt":{"port":70000}})");
    ConfigStore s;
    CHECK(!s.load(cfg) && known(s) && shutter1UpLow(cfg));
  }
  {
    // A stored wiring that is itself wrong is not trusted.
    oldBoard(R"({"shutters":[{"relay":{"up_pin":18,"down_pin":1,"active_high":true}},{"relay":{"up_pin":10,"down_pin":11,"active_high":true}}]})");
    ConfigStore s;
    CHECK(!s.load(cfg) && !known(s));
  }
  {
    // Settings without the relay part do not count as knowing the wiring.
    Preferences::store().clear();
    Preferences p;
    p.begin("sc_cfg");
    p.putBytes("json", "{}", 2);
    ConfigStore s;
    CHECK(s.load(cfg) && !known(s));
  }
  {
    // A new board: unknown, also after other settings were saved; then confirmed.
    Preferences::store().clear();
    ConfigStore s;
    String e, w;
    CHECK(!s.load(cfg) && !known(s));
    CHECK(patch(s, cfg, R"({"wifi":{"ssid":"home"},"shutters":[{"relay":{"dead_time_ms":600}}]})", e, w));
    ConfigStore again;
    CHECK(again.load(cfg) && !known(again));
    CHECK(again.confirmWiring(cfg) && known(again));
    ConfigStore third;
    CHECK(third.load(cfg) && known(third));
  }
  {
    // A changed polarity reaches the second copy; a damaged copy is not used.
    Preferences::store().clear();
    ConfigStore s;
    String e, w;
    s.load(cfg);
    s.confirmWiring(cfg);
    CHECK(patch(s, cfg, R"({"shutters":[{},{"relay":{"down_active_high":false}}]})", e, w));
    s.erase();
    CHECK(!s.load(cfg) && known(s) && !cfg.shutters[1].relay.downActiveHigh);
    Preferences::store()["sc_hw"]["wiring"][5] ^= 1;
    CHECK(!s.load(cfg) && !known(s));
  }
  {
    // A write that fails changes nothing.
    oldBoard("{}");
    ConfigStore s;
    String e, w;
    s.load(cfg);
    Preferences::failWrites() = true;
    CHECK(!patch(s, cfg, R"({"shutters":[{"relay":{"up_active_high":true}}]})", e, w));
    Preferences::failWrites() = false;
    CHECK(shutter1UpLow(cfg));
    CHECK(s.load(cfg) && shutter1UpLow(cfg));
  }
}

static bool pinsAre(const ShutterConfig& s, Relays r, Buttons b) {
  return s.relay.upPin == r.up && s.relay.downPin == r.down && s.buttons == b;
}

static void testSketchChanges() {
  printf("Lines that are added, changed and removed in the sketch\n");
  AppConfig cfg;
  String e, w;
  // Both shutters known, down relay of shutter 2 on LOW, with settings of its own.
  auto board = [&] {
    sketch({k1, k2});
    Preferences::store().clear();
    ConfigStore s;
    s.load(cfg);
    s.confirmWiring(cfg);
    CHECK(patch(s, cfg, R"({"shutters":[{"name":"A"},{"name":"B","travel_up_s":31,"relay":{"down_active_high":false}}]})", e, w));
  };

  {  // One more: it waits for its confirmation, the others go on.
    board();
    sketch({k3, k1, k2});  // in any order
    ConfigStore s;
    CHECK(s.load(cfg) && s.lastLoadOk() && s.wiringKnownMask() == 3);
    CHECK(cfg.shutters[2].present && pinsAre(cfg.shutters[2], k3.relays, k3.buttons));
    CHECK(strcmp(cfg.shutters[2].name, "Shutter 3") == 0 && strcmp(cfg.shutters[1].name, "B") == 0);
    CHECK(patch(s, cfg, R"({"shutters":[{},{},{"name":"C"}]})", e, w));  // no confirmation
    CHECK(s.load(cfg) && s.wiringKnownMask() == 3 && strcmp(cfg.shutters[2].name, "C") == 0);
    CHECK(patch(s, cfg, R"({"shutters":[{},{},{"relay":{"up_pin":6,"down_pin":7,"up_active_high":false,"down_active_high":true}}]})", e, w));
    CHECK(s.wiringKnownMask() == 7);
    s.erase();
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 7 && !cfg.shutters[2].relay.upActiveHigh);
  }
  {  // Other relay pins: used, but not before they were confirmed. The polarity stays.
    board();
    const Line moved{2, {6, 7}, k2.buttons};
    sketch({k1, moved});
    ConfigStore s;
    CHECK(s.load(cfg) && s.wiringKnownMask() == 1 && pinsAre(cfg.shutters[1], moved.relays, moved.buttons));
    CHECK(!cfg.shutters[1].relay.downActiveHigh && cfg.shutters[1].travelUpMs == 31000);
    CHECK(patch(s, cfg, R"({"shutters":[{},{"name":"D"}]})", e, w));
    CHECK(s.load(cfg) && s.wiringKnownMask() == 1);
    s.erase();  // a factory reset does not confirm anything either
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 1 && pinsAre(cfg.shutters[1], moved.relays, moved.buttons));
    CHECK(s.confirmWiring(cfg) && known(s));
    s.erase();
    CHECK(!s.load(cfg) && known(s) && pinsAre(cfg.shutters[1], moved.relays, moved.buttons));
  }
  {  // Only the second copy is left when the pins change.
    board();
    ConfigStore s;
    s.erase();
    sketch({k1, {2, {6, 7}, k2.buttons}});
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 1 && cfg.shutters[1].relay.upPin == 6);
  }
  {  // Pins changed in the settings stay, until the line in the sketch changes.
    board();
    ConfigStore s;
    s.load(cfg);
    CHECK(patch(s, cfg, R"({"shutters":[{},{"relay":{"up_pin":6,"down_pin":7},"buttons":{"up":3}}]})", e, w));
    CHECK(s.load(cfg) && known(s) && pinsAre(cfg.shutters[1], {6, 7}, {3, 22, 23}));
    s.erase();
    CHECK(!s.load(cfg) && known(s) && pinsAre(cfg.shutters[1], {6, 7}, {3, 22, 23}));
    sketch({k1, {2, {10, 15}, {21, 22, 23}}});
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 1 && pinsAre(cfg.shutters[1], {10, 15}, {3, 22, 23}));
  }
  {  // The example for three shutters in README.md.
    board();
    sketch({k1, {2, k2.relays, {21, 22, 4}}, {3, {3, 23}, {5, 6, 7}}});
    ConfigStore s;
    CHECK(s.load(cfg) && s.lastLoadOk() && known(s) && cfg.shutters[1].buttons.down == 4 && cfg.shutters[2].present);
  }
  {  // Other button pins: nothing dangerous, used at once.
    board();
    sketch({k1, {2, k2.relays, {3, 4, kNoPin}}});
    ConfigStore s;
    CHECK(s.load(cfg) && known(s) && pinsAre(cfg.shutters[1], k2.relays, {3, 4, kNoPin}));
  }
  {  // A pin that is taken: only the new shutter is left out, whatever its number.
    board();
    sketch({k1, k2, {3, {6, 18}, {3, 4, 5}}});
    ConfigStore s;
    CHECK(s.load(cfg) && !s.lastLoadOk() && known(s) && !cfg.shutters[2].present);
    CHECK(strstr(s.loadMessages().c_str(), "Shutter 3 is not used") && strcmp(cfg.shutters[1].name, "B") == 0);
    CHECK(patch(s, cfg, R"({"shutters":[{"name":"still works"}]})", e, w));

    sketch({k2});
    Preferences::store().clear();
    s.load(cfg);
    s.confirmWiring(cfg);
    sketch({{1, {0, 10}, {18, 19, 20}}, k2});
    CHECK(s.load(cfg) && s.wiringKnownMask() == 2 && !cfg.shutters[0].present && cfg.shutters[1].present);

    sketch({k1, {2, {0, 11}, k2.buttons}, {3, {12, 7}, {3, 4, 5}}});  // on a new board; 12 is USB
    Preferences::store().clear();
    s.load(cfg);
    CHECK(cfg.shutters[0].present && !cfg.shutters[1].present && !cfg.shutters[2].present && s.loadMessages().length());
  }
  {  // A line less: its settings are not in the way, and its pins are free.
    board();
    sketch({k1, {3, k2.relays, k2.buttons}});
    ConfigStore s;
    CHECK(s.load(cfg) && s.lastLoadOk() && s.wiringKnownMask() == 1 && !cfg.shutters[1].present && cfg.shutters[2].present);
    JsonDocument d;
    ConfigStore::toJson(cfg, d.to<JsonObject>(), false);
    CHECK(d["shutters"].size() == 3 && d["shutters"][1].is<JsonObject>() && d["shutters"][1].size() == 0);
    CHECK(patch(s, cfg, R"({"shutters":[{},{},{"name":"C"}]})", e, w));
    CHECK(!patch(s, cfg, R"({"shutters":[{},{"name":"B"}]})", e, w) && strstr(e.c_str(), "there is no shutter 2"));
    CHECK(!patch(s, cfg, R"({"shutters":[{},{},{},{},{},{},{},{},{"name":"9"}]})", e, w));
    CHECK(s.load(cfg) && strcmp(cfg.shutters[2].name, "C") == 0);
  }
  {  // One shutter, and none.
    sketch({k1});
    Preferences::store().clear();
    ConfigStore s;
    s.load(cfg);
    CHECK(s.confirmWiring(cfg) && s.load(cfg) && s.wiringKnownMask() == 1);
    sketch({});
    CHECK(s.load(cfg) && s.lastLoadOk() && s.wiringKnownMask() == 0);
  }
  sketch({k1, k2});
}

static bool lightIs(const LightConfig& l, int8_t relay, bool activeHigh, int8_t button) {
  return l.present && l.relayPin == relay && l.relayActiveHigh == activeHigh && l.buttonPin == button;
}

static void testLights() {
  printf("Lights: settings of their own, between the shutters, alone, and in place of a shutter\n");
  AppConfig cfg;
  String e, w;
  auto toJson = [&] {
    JsonDocument d;
    ConfigStore::toJson(cfg, d.to<JsonObject>(), false);
    return d;
  };
  {  // A light is added to a board that works: only the light waits for its confirmation.
    sketch({k1, k2});
    Preferences::store().clear();
    ConfigStore s;
    s.load(cfg);
    s.confirmWiring(cfg);
    CHECK(patch(s, cfg, R"({"shutters":[{"name":"A"},{"name":"B","travel_up_s":31}]})", e, w));
    sketch({k1, light(3, 6, 7), k2});
    CHECK(s.load(cfg) && s.lastLoadOk() && s.wiringKnownMask() == 3);
    CHECK(lightIs(cfg.lights[2], 6, true, 7) && !strcmp(cfg.lights[2].name, "Light 3"));
    CHECK(!cfg.shutters[2].present && !cfg.lights[0].present && !strcmp(cfg.shutters[1].name, "B"));
    CHECK(patch(s, cfg, R"({"lights":[{},{},{"name":"Kitchen"}]})", e, w) && s.wiringKnownMask() == 3);
    CHECK(s.load(cfg) && !strcmp(cfg.lights[2].name, "Kitchen") && s.wiringKnownMask() == 3);
    JsonDocument d = toJson();
    CHECK(d["shutters"].size() == 2 && d["lights"].size() == 3 && d["lights"][0].is<JsonObject>() && d["lights"][0].size() == 0);
    CHECK(d["lights"][2]["relay"]["pin"] == 6 && d["lights"][2]["button"] == 7);

    // The polarity (with the pin) confirms it, and survives a factory reset like that of a shutter.
    CHECK(patch(s, cfg, R"({"lights":[{},{},{"relay":{"pin":6,"active_high":false}}]})", e, w));
    CHECK(s.wiringKnownMask() == 7);
    s.erase();
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 7 && lightIs(cfg.lights[2], 6, false, 7));
    CHECK(!strcmp(cfg.lights[2].name, "Light 3"));

    // Wrong patches change nothing.
    for (const char* bad : {R"({"lights":[{"name":"x"}]})", R"({"lights":5})", R"({"lights":[{},{},{"name":""}]})",
                            R"({"lights":[{},{},{"relay":{"pin":18}}]})", R"({"lights":[{},{},{"relay":{"pin":-1}}]})",
                            R"({"lights":[{},{},{"button":12}]})", R"({"shutters":[{},{},{"name":"x"}]})"})
      CHECK(!patch(s, cfg, bad, e, w) && e.length());
    CHECK(lightIs(cfg.lights[2], 6, false, 7));

    // Another relay pin in the sketch: confirmed again first. Another button: used at once.
    CHECK(s.save(cfg));
    sketch({k1, light(3, 15, 7), k2});
    CHECK(s.load(cfg) && s.wiringKnownMask() == 3 && lightIs(cfg.lights[2], 15, false, 7));
    sketch({k1, light(3, 6, 4), k2});
    CHECK(s.load(cfg) && s.wiringKnownMask() == 7 && lightIs(cfg.lights[2], 6, false, 4));

    // The number becomes a shutter, and a light again: never with the wiring of the other kind.
    sketch({k1, {3, {6, 7}, {3, 4, 5}}, k2});
    CHECK(s.load(cfg) && s.lastLoadOk() && s.wiringKnownMask() == 3 && cfg.shutters[2].present && !cfg.lights[2].present);
    CHECK(s.confirmWiring(cfg) && s.wiringKnownMask() == 7);
    sketch({k1, light(3, 6, 7), k2});
    CHECK(s.load(cfg) && s.wiringKnownMask() == 3 && lightIs(cfg.lights[2], 6, true, 7));
    s.erase();
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 3);
  }
  {  // Only lights.
    sketch({light(2, 0, 18), light(1, 1)});
    Preferences::store().clear();
    ConfigStore s;
    CHECK(!s.load(cfg) && s.wiringKnownMask() == 0 && s.confirmWiring(cfg) && s.wiringKnownMask() == 3);
    CHECK(s.load(cfg) && s.lastLoadOk() && s.wiringKnownMask() == 3 && lightIs(cfg.lights[0], 1, true, kNoPin));
    CHECK(toJson()["shutters"].size() == 0);
  }
  {  // A pin that is taken: only that device is left out.
    sketch({k1, light(2, 18)});
    Preferences::store().clear();
    ConfigStore s;
    s.load(cfg);
    CHECK(cfg.shutters[0].present && !cfg.lights[1].present && strstr(s.loadMessages().c_str(), "Light 2 is not used"));
    sketch({k1, light(2, 6, 0)});
    s.load(cfg);
    CHECK(cfg.shutters[0].present && !cfg.lights[1].present);
    // The one that worked before keeps the pin, also when its number is higher.
    sketch({light(5, 6)});
    Preferences::store().clear();
    s.load(cfg);
    s.confirmWiring(cfg);
    sketch({{1, {6, 7}, {3, 4, 5}}, light(5, 6)});
    CHECK(s.load(cfg) && !cfg.shutters[0].present && lightIs(cfg.lights[4], 6, true, kNoPin));
  }
  {  // As many as there are pins, up to the highest number.
    std::vector<Line> lines;
    const int8_t pins[] = {0, 1, 3, 4, 5, 6, 7, 10, 11, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
    for (int8_t p : pins) lines.push_back(light(static_cast<uint8_t>(kMaxDevices - lines.size()), p));
    sketch(lines);
    Preferences::store().clear();
    ConfigStore s;
    s.load(cfg);
    CHECK(s.confirmWiring(cfg) && s.load(cfg) && s.lastLoadOk());
    int n = 0;
    for (const LightConfig& l : cfg.lights) n += l.present;
    CHECK(n == 19 && lightIs(cfg.lights[kMaxDevices - 1], 0, true, kNoPin) && s.wiringKnownMask() >> (kMaxDevices - 1) == 1);
    s.erase();
    CHECK(!s.load(cfg) && s.wiringKnown(kMaxDevices - 1) && s.wiringKnown(kMaxDevices - 19) && !s.wiringKnown(0));
  }
  // A new name works at once, a new pin after a restart.
  sketch({k1, light(3, 6, 7)});
  makeDefaultConfig(cfg);
  AppConfig b = cfg;
  strcpy(b.lights[2].name, "Hall");
  CHECK(!ConfigStore::restartNeeded(cfg, b));
  b.lights[2].relayActiveHigh = false;
  CHECK(ConfigStore::restartNeeded(cfg, b));
  sketch({k1, k2});
}

// The second copy of the wiring as firmware 3.4 wrote it: 8 shutters, 13 bytes each.
static void testFirmware34() {
  printf("The wiring record of firmware 3.4\n");
  std::vector<uint8_t> rec(4 + 8 * 13);
  const uint8_t head[] = {2, 9, 8, 2};
  const uint8_t one[] = {1, 0, 1, 0, 1, 18, 19, 20, 0, 1, 18, 19, 20};
  const uint8_t two[] = {1, 10, 11, 1, 1, 21, 0xFF, 23, 10, 11, 21, 0xFF, 23};
  std::copy(head, head + 4, rec.begin());
  std::copy(one, one + 13, rec.begin() + 4);
  std::copy(two, two + 13, rec.begin() + 4 + 13);
  uint32_t h = 2166136261u;
  for (uint8_t b : rec) h = (h ^ b) * 16777619u;
  for (int i = 0; i < 4; ++i) rec.push_back(static_cast<uint8_t>(h >> (8 * i)));
  Preferences::store().clear();
  Preferences::store()["sc_hw"]["wiring"] = rec;
  sketch({k1, light(3, 6), {2, {10, 11}, {21, 23}}});
  AppConfig cfg;
  ConfigStore s;
  CHECK(!s.load(cfg) && s.wiringKnownMask() == 3 && shutter1UpLow(cfg) && cfg.shutters[1].buttons.stop == kNoPin);
  CHECK(lightIs(cfg.lights[2], 6, true, kNoPin));
  CHECK(s.confirmWiring(cfg) && Preferences::store()["sc_hw"]["wiring"][0] == 3);
  s.erase();
  CHECK(!s.load(cfg) && s.wiringKnownMask() == 7 && shutter1UpLow(cfg));
  // The number of a known shutter is a light now: its record does not count.
  Preferences::store()["sc_hw"]["wiring"] = rec;
  sketch({light(1, 0)});
  CHECK(!s.load(cfg) && s.wiringKnownMask() == 0);
  sketch({k1, k2});
}

// What a board with firmware 3.3 has in its flash.
static void testFirmware33() {
  printf("The settings and the wiring record of firmware 3.3\n");
  const uint8_t slots[] = {0, 1, 0, 1, 18, 19, 20, 10, 11, 1, 1, 21, 22, 23};
  std::vector<uint8_t> rec = {1, 9, 8, 2};
  rec.insert(rec.end(), slots, slots + sizeof(slots));
  rec.insert(rec.end(), {0, 0});
  uint32_t h = 2166136261u;
  for (uint8_t b : rec) h = (h ^ b) * 16777619u;
  for (int i = 0; i < 4; ++i) rec.push_back(static_cast<uint8_t>(h >> (8 * i)));
  auto flash = [&](const char* settings) {
    Preferences::store().clear();
    Preferences::store()["sc_hw"]["wiring"] = rec;
    Preferences p;
    p.begin("sc_cfg");
    if (settings) p.putBytes("json", settings, strlen(settings));
  };
  const char* text = R"({"version":5,"shutters":[{"name":"A","relay":{"up_pin":0,"down_pin":1,"up_active_high":false,"down_active_high":true},)"
                     R"("buttons":{"up":18,"stop":19,"down":20}},{"name":"B","relay":{"up_pin":10,"down_pin":11,"up_active_high":true,)"
                     R"("down_active_high":true},"buttons":{"up":21,"stop":22,"down":23}}],"wiring_known":true})";
  AppConfig cfg;
  ConfigStore s;
  flash(text);
  CHECK(s.load(cfg) && s.lastLoadOk() && known(s) && shutter1UpLow(cfg) && strcmp(cfg.shutters[1].name, "B") == 0);
  String e, w;  // the next change is stored in the new form
  CHECK(patch(s, cfg, R"({"shutters":[{},{"buttons":{"stop":-1}}]})", e, w));
  CHECK(Preferences::store()["sc_hw"]["wiring"][0] == 3);
  s.erase();
  CHECK(!s.load(cfg) && known(s) && shutter1UpLow(cfg));
  flash(nullptr);  // after a factory reset
  CHECK(!s.load(cfg) && known(s) && shutter1UpLow(cfg));
  // Updated together with other pins in the sketch: those are not confirmed.
  flash(text);
  sketch({{1, {6, 7}, k1.buttons}, k2});
  CHECK(s.load(cfg) && s.wiringKnownMask() == 2 && cfg.shutters[0].relay.upPin == 6 && shutter1UpLow(cfg));
  // One of the two, and one that did not exist.
  flash(text);
  sketch({k1, k3});
  CHECK(s.load(cfg) && s.wiringKnownMask() == 1);
  sketch({k1, k2});
}

static void testPercent() {
  printf("Numbers typed by hand\n");
  float v = -1;
  CHECK(parsePercent("0", v) && v == 0);
  CHECK(parsePercent("100", v) && v == 100);
  CHECK(parsePercent("42.5", v) && v == 42.5f);
  for (const char* bad : {"", "abc", "nan", "inf", "1.2bad", "1.2.3", "101", "-1", "0x10", "1e1", " 5", "5 ", ".", "+5"})
    CHECK(!parsePercent(bad, v));
  CHECK(!parsePercent(nullptr, v) && v == 42.5f);
}

int main() {
  sketch({k1, k2});
  testPercent();
  testSketchChanges();
  testLights();
  testFirmware33();
  testFirmware34();
  testWiring();
  testDefaults();
  testRoundTrip();
  testPatchSeconds();
  testSecrets();
  testRejected();
  testShutterList();
  testRestartNeeded();
  testHaEntities();
  testCorruptStorage();
  if (gFailures) {
    printf("\n%d check(s) FAILED\n", gFailures);
    return 1;
  }
  printf("\nAll tests passed\n");
  return 0;
}
