// Host test of a firmware that has only some of the parts (Features.h). run_tests.sh builds
// it once for every possible choice, with all the device code, and it checks that the chosen
// parts work, that nothing is left of the others, and that flash written by a firmware with
// other parts does no harm.

#include <ArduinoJson.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <stdarg.h>

#include <memory>
#include <vector>

#include "../src/config/ConfigStore.h"
#include "../src/config/Defaults.h"
#include "../src/core/Log.h"
#include "../src/device/JsonCommand.h"
#include "../src/input/ButtonManager.h"
#include "../src/input/Pairing.h"
#include "../src/light/Light.h"
#include "../src/net/HaEntities.h"
#include "../src/rf/RemoteControl.h"
#include "../src/shutter/ShutterController.h"

using namespace sc;

uint32_t gNowMs = 1000;
int gPin[64];
bool gPinReady[64];

namespace sc {
void Log::begin(Print&) {}
void Log::setLevel(LogLevel) {}
LogLevel Log::level() { return LogLevel::Debug; }
void Log::write(LogLevel, const char*, const char*, ...) {}
void Log::history(String& out) { out = ""; }
}  // namespace sc

int esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* out) {
  static std::vector<std::unique_ptr<FakeTimer>> timers;
  timers.emplace_back(new FakeTimer{a->callback, a->arg, false, 0});
  *out = timers.back().get();
  return 0;
}
int esp_timer_start_once(esp_timer_handle_t, uint64_t) { return 0; }
int esp_timer_stop(esp_timer_handle_t) { return 0; }
int esp_register_shutdown_handler(shutdown_handler_t) { return 0; }

static int gFailures = 0;
#define CHECK(cond)                                            \
  do {                                                         \
    if (!(cond)) {                                             \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                             \
    }                                                          \
  } while (0)

// What a firmware with every part has stored: shutter 1 with a remote of its own, light 3,
// and a receiver on another pin.
static const char* kFullSettings =
    "{\"version\":7,\"shutters\":[{\"name\":\"Salon\",\"travel_up_s\":21.5,\"relay\":{\"up_pin\":0,\"down_pin\":1},"
    "\"buttons\":{\"up\":18,\"stop\":19,\"down\":20},\"remote\":{\"listen\":true,\"remote_id\":\"123456\",\"up\":\"77\"},"
    "\"code_pins\":[0,1,18,19,20]}],"
    "\"lights\":[{},{},{\"name\":\"Lamp\",\"relay\":{\"pin\":3},\"button\":6,\"code_pins\":[3,6]}],"
    "\"device\":{\"name\":\"Home\"},\"wifi\":{\"ssid\":\"Net\",\"password\":\"pw\"},"
    "\"mqtt\":{\"position_report_ms\":2000},\"buttons\":{\"debounce_ms\":30,\"long_press_ms\":2000,\"long_press_all\":true},"
    "\"rf\":{\"rx_pin\":15,\"press_end_ms\":800}}";

static void storeFullSettings() {
  Preferences::store().clear();
  Preferences p;
  p.begin("sc_cfg", false);
  p.putBytes("json", kFullSettings, strlen(kFullSettings));
}

struct Board {
  // The lines of the sketch, of the parts there are.
#if SC_SHUTTERS
  Shutter shutter{1, Relays{0, 1}, Buttons{18, 19, 20}};
  ShutterController controller;
#endif
#if SC_LIGHTS
  Light light{3, Relay{3}, Button{6}};
#endif
#if SC_REMOTES
  RemoteControl remotes;
#endif
  Pairing pairing{7};
  AppConfig cfg;
  ConfigStore store;
  ButtonManager buttons;
  bool ok, buttonsOk;

  Board() {
    for (int& p : gPin) p = HIGH;  // buttons released
    store.load(cfg);
    ok = Device::beginAll(Device::Context{&cfg, &store});
#if SC_SHUTTERS
    controller.begin();
    buttonsOk = buttons.begin(cfg, controller);
#else
    buttonsOk = buttons.begin(cfg);
#endif
#if SC_REMOTES
    remotes.begin(cfg, store, controller);
#endif
    run(600);
  }
  void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      gNowMs += 10;
      buttons.loop(gNowMs);
      Device::loopAll(gNowMs);
    }
  }
  void click(int pin) {
    gPin[pin] = LOW;
    run(100);
    gPin[pin] = HIGH;
    run(100);
  }
};

static JsonDocument settingsOf(const AppConfig& cfg) {
  JsonDocument doc;
  ConfigStore::toJson(cfg, doc.to<JsonObject>(), false);
  return doc;
}

static void testSettings() {
  printf("The settings have the chosen parts and nothing else\n");
  Preferences::store().clear();
  Board b;
  CHECK(b.ok && b.buttonsOk);
  const JsonDocument s = settingsOf(b.cfg);
  CHECK(s["shutters"].is<JsonArrayConst>() == bool(SC_SHUTTERS));
  CHECK(s["buttons"]["long_press_all"].is<bool>() == bool(SC_SHUTTERS));
  CHECK(!s["mqtt"]["position_report_ms"].isNull() == bool(SC_SHUTTERS));
  CHECK(s["lights"].is<JsonArrayConst>() == bool(SC_LIGHTS));
  CHECK(s["rf"].is<JsonObjectConst>() == bool(SC_REMOTES));
  CHECK(s["shutters"][0]["remote"].is<JsonObjectConst>() == bool(SC_REMOTES));
  CHECK(s["wifi"].is<JsonObjectConst>() && s["mqtt"]["host"].is<const char*>());

  // Every Home Assistant entity of the board is one of these settings.
  size_t n;
  const ha::Entity* e = ha::deviceEntities(n);
  for (size_t i = 0; i < n; ++i) {
    JsonVariantConst v = s.as<JsonVariantConst>();
    std::string path = e[i].path;
    for (size_t at = 0; at != std::string::npos;) {
      const size_t dot = path.find('.', at);
      v = v[path.substr(at, dot == std::string::npos ? dot : dot - at)];
      at = dot == std::string::npos ? dot : dot + 1;
    }
    if (v.isNull()) printf("  %s\n", e[i].path);
    CHECK(!v.isNull());
  }
}

static void testFlashOfOtherFirmware() {
  printf("Settings of a firmware with every part: the chosen ones are used\n");
  storeFullSettings();
  for (int start = 0; start < 2; ++start) {  // the second time from what this firmware saved
    Board b;
    CHECK(b.ok && b.store.lastLoadOk());
    CHECK(!strcmp(b.cfg.device.name, "Home") && !strcmp(b.cfg.wifi.ssid, "Net") && b.cfg.buttons.debounceMs == 30);
#if SC_SHUTTERS
    CHECK(!strcmp(b.cfg.shutters[0].name, "Salon") && b.cfg.shutters[0].travelUpMs == 21500 && b.cfg.buttons.longPressAll);
#endif
#if SC_LIGHTS
    CHECK(!strcmp(b.cfg.lights[2].name, "Lamp"));
#endif
#if SC_REMOTES
    CHECK(b.cfg.rf.rxPin == 15 && b.cfg.shutters[0].rf.remoteId == 0x123456);
#endif
    CHECK(b.store.save(b.cfg));
  }
  // The second copy of the pins always names a receiver pin that a firmware with the
  // receiver can use (byte 3 of the record).
  const auto& record = Preferences::store()["sc_hw"]["wiring"];
  CHECK(record.size() > 4 && static_cast<int8_t>(record[3]) == (SC_REMOTES ? 15 : 2));
}

static void testReceiverPin() {
  printf("GPIO 2 is free without the receiver\n");
  Preferences::store().clear();
  for (int& p : gPin) p = HIGH;
#if SC_LIGHTS
  Light onTwo{5, Relay{2}};
  const auto present = [](const AppConfig& c) { return c.lights[4].present; };
#else
  Shutter onTwo{5, Relays{2, 3}};
  const auto present = [](const AppConfig& c) { return c.shutters[4].present; };
#endif
  AppConfig cfg;
  ConfigStore store;
  store.load(cfg);
  CHECK(present(cfg) == !SC_REMOTES);
}

static void testCommands() {
  printf("Commands: only those of the chosen parts\n");
  Preferences::store().clear();
  Board b;
  DeviceAction a;
  JsonCommand c;
  const char* rest = nullptr;
  CHECK(parseAction("open", a) == bool(SC_SHUTTERS) && parseAction("stop", a) == bool(SC_SHUTTERS));
  CHECK(parseAction("on", a) == bool(SC_LIGHTS) && parseAction("OFF", a) == bool(SC_LIGHTS));
  CHECK(parseJsonCommand("{\"action\":\"position\",\"position\":40}", c) == bool(SC_SHUTTERS));
  CHECK(parseJsonCommand("{\"action\":\"on\"}", c) == bool(SC_LIGHTS));
  CHECK((Device::ofTopic("shutter1/set", rest) != nullptr) == bool(SC_SHUTTERS));
  CHECK((Device::ofTopic("light3/set", rest) != nullptr) == bool(SC_LIGHTS));
#if SC_SHUTTERS
  b.click(18);
  b.run(500);
  CHECK(gPin[0] == HIGH && gPin[1] == LOW);
  b.click(19);
  CHECK(gPin[0] == LOW && gPin[1] == LOW);
#endif
#if SC_LIGHTS
  b.click(6);
  CHECK(gPin[3] == HIGH);
  b.click(6);
  CHECK(gPin[3] == LOW);
#endif
#if SC_REMOTES
  const RemoteCodes& r = b.cfg.shutters[0].rf;
  b.remotes.onRfCode(RfEvent{aok::build(0xA3, r.remoteId, r.channel, static_cast<uint8_t>(r.down)), 3, false, gNowMs});
  b.run(1000);
  CHECK(gPin[1] == HIGH);
  b.controller.command(0, DeviceAction::Stop, 0, CommandSource::App);
#endif
}

static void testBoardButtons() {
  printf("The pairing and reset buttons work with every choice\n");
  Preferences::store().clear();
  Board b;
  gPin[7] = LOW;
  b.run(5500);
  CHECK(b.buttons.gestureReady());
  gPin[7] = HIGH;
  b.run(300);
  CHECK(b.buttons.takeGestureEvent() == StopGesture::Event::StartSmartConfig);
  gPin[9] = LOW;
  b.run(9000);
  CHECK(!b.buttons.takeFactoryResetRequest());
  b.run(1500);
  CHECK(b.buttons.takeFactoryResetRequest());
}

int main() {
  printf("shutters %d, remotes %d, lights %d\n", SC_SHUTTERS, SC_REMOTES, SC_LIGHTS);
  testSettings();
  testFlashOfOtherFirmware();
  testReceiverPin();
  testCommands();
  testBoardButtons();
  if (gFailures) {
    printf("%d check(s) FAILED\n", gFailures);
    return 1;
  }
  printf("All tests of these parts passed\n");
  return 0;
}
