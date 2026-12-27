// Host test of the whole movement path with the real code: the devices of the sketch,
// buttons, controller, position model and relay driver on a simulated board (clock,
// pins, flash, timers). Most scenarios are a fault that was possible in firmware 3.2.3.

#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_system.h>
#include <math.h>
#include <stdarg.h>

#include <memory>
#include <vector>

#include "../src/config/Defaults.h"
#include "../src/core/Log.h"
#include "../src/input/ButtonManager.h"
#include "../src/input/Pairing.h"
#include "../src/light/Light.h"
#include "../src/shutter/Shutter.h"
#include "../src/shutter/ShutterController.h"

using namespace sc;

uint32_t gNowMs = 1000;
int gPin[64];
bool gPinReady[64];

namespace sc {
void Log::begin(Print&) {}
void Log::setLevel(LogLevel) {}
LogLevel Log::level() { return LogLevel::Debug; }
static String gLog;
void Log::write(LogLevel, const char*, const char* fmt, ...) {
  char line[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  gLog += line;
  gLog += "\n";
}
void Log::history(String& out) { out = ""; }
}  // namespace sc

static std::vector<std::unique_ptr<FakeTimer>> gTimers;
static shutdown_handler_t gShutdown = nullptr;
int esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* out) {
  gTimers.emplace_back(new FakeTimer{a->callback, a->arg, false, 0});
  *out = gTimers.back().get();
  return 0;
}
int esp_timer_start_once(esp_timer_handle_t t, uint64_t us) {
  t->running = true;
  t->atUs = gNowMs * 1000ULL + us;
  return 0;
}
int esp_timer_stop(esp_timer_handle_t t) {
  t->running = false;
  return 0;
}
int esp_register_shutdown_handler(shutdown_handler_t h) {
  gShutdown = h;
  return 0;
}

static int gFailures = 0;
#define CHECK(cond)                                            \
  do {                                                         \
    if (!(cond)) {                                             \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                             \
    }                                                          \
  } while (0)

static bool near(float a, float b, float tol = 1.0f) { return fabsf(a - b) <= tol; }

// The constructors in the sketch. They run at every start of the board.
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
static std::vector<Line> gSketch = {k1, k2};
static std::vector<std::vector<int8_t>> gPairingLines = {{19, 22}};
static std::vector<std::unique_ptr<Device>> gDevices;
static std::vector<std::unique_ptr<Pairing>> gPairings;
static void construct() {
  gPairings.clear();
  for (const auto& p : gPairingLines) gPairings.emplace_back(p.size() > 1 ? new Pairing(p[0], p[1]) : new Pairing(p[0]));
  gDevices.clear();
  for (const Line& l : gSketch) {
    if (l.isLight) gDevices.emplace_back(new Light(l.number, Relay{l.relays.up}, Button{l.buttons.up}));
    else gDevices.emplace_back(new Shutter(l.number, l.relays, l.buttons));
  }
}

// The board as wired: relay UP of shutter 1 is low-level triggered, the others high.
struct Board {
  AppConfig cfg;
  ConfigStore store;
  std::unique_ptr<ShutterController> c;
  std::unique_ptr<ButtonManager> b;
  bool ok = false;  // every device could be started
  bool pairingOk = false;
  bool settingUp = false;  // EZ or AP mode is on

  static void flashNew() {
    Preferences::failWrites() = false;
    Preferences::store().clear();
    for (int& p : gPin) p = HIGH;  // buttons released
    construct();
    ConfigStore s;
    AppConfig c;
    s.load(c);
    c.shutters[0].relay.upActiveHigh = false;
    for (ShutterConfig& sh : c.shutters) sh.travelUpMs = sh.travelDownMs = 10000;
    s.confirmWiring(c);
  }
  void boot() {
    gTimers.clear();
    construct();
    store.load(cfg);
    c.reset(new ShutterController);
    b.reset(new ButtonManager);
    ok = Device::beginAll(Device::Context{&cfg, &store});
    c->begin(cfg, store);
    pairingOk = b->begin(cfg, *c);
    run(600);  // the reverse delay after a start
  }
  Board() { boot(); }

  bool up(int i) const { return (gPin[cfg.shutters[i].relay.upPin] == HIGH) == (i != 0); }
  bool down(int i) const { return gPin[cfg.shutters[i].relay.downPin] == HIGH; }
  bool off(int i) const { return !up(i) && !down(i); }
  void press(int pin, bool on = true) { gPin[pin] = on ? LOW : HIGH; }
  void pass() {
    b->loop(gNowMs, settingUp);
    loop(gNowMs);
    for (int i = 0; i < kMaxDevices; ++i)
      if (Shutter::at(i)) CHECK(!(up(i) && down(i)));
  }
  void loop(uint32_t now) {
    c->loop(now);
    Device::loopAll(now);
  }
  void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      gNowMs += 10;
      for (auto& tm : gTimers)
        if (tm->running && gNowMs * 1000ULL >= tm->atUs) { tm->running = false; tm->callback(tm->arg); }
      pass();
    }
  }
  bool cmd(int i, DeviceAction a, float p = 0, CommandSource s = CommandSource::Cloud) {
    return c->command(static_cast<uint8_t>(i), a, p, s);
  }
  void rf(int i, int16_t code) {
    const RemoteCodes& r = cfg.shutters[i].rf;
    rfRaw(r.remoteId, r.channel, code);
  }
  void rfRaw(uint32_t id, uint16_t ch, int16_t code);
  float pos(int i) const { return Shutter::at(i)->model().position(); }
  bool known(int i) const { return Shutter::at(i)->model().positionKnown(); }
  bool idle(int i) const { return Shutter::at(i)->model().idle(); }
};

void Board::rfRaw(uint32_t id, uint16_t ch, int16_t code) {
  c->onRfCode(RfEvent{aok::build(0xA3, id, ch, static_cast<uint8_t>(code)), 3, false, gNowMs});
}

static constexpr auto Open = DeviceAction::Open;
static constexpr auto Close = DeviceAction::Close;
static constexpr auto Stop = DeviceAction::Stop;
static constexpr auto Pos = DeviceAction::SetPosition;

static void setKnown(Board& x, float p0, float p1 = 0) {
  Shutter::at(0)->calibrate(p0);
  if (Shutter::at(1)) Shutter::at(1)->calibrate(p1);
}

// How often the log has this text.
static int logged(const char* text) {
  int n = 0;
  for (const char* p = gLog.c_str(); (p = strstr(p, text)); p += strlen(text)) ++n;
  return n;
}

static void testUnknownWiring() {
  printf("Unknown wiring: no relay pin is touched\n");
  Preferences::store().clear();
  for (int& p : gPin) p = 7;
  construct();
  AppConfig cfg;
  ConfigStore store;
  store.load(cfg);
  ShutterController c;
  CHECK(!Device::beginAll(Device::Context{&cfg, &store}));
  c.begin(cfg, store);
  gLog = "";
  CHECK(!c.command(0, Open, 0, CommandSource::App));
  CHECK(logged("1: ignored open, the wiring is not confirmed") == 1);
  for (int i = 0; i < 10; ++i) { gNowMs += 500; c.loop(gNowMs); Device::loopAll(gNowMs); }
  for (int i = 0; i < 2; ++i) CHECK(gPin[cfg.shutters[i].relay.upPin] == 7 && gPin[cfg.shutters[i].relay.downPin] == 7);

  // Another reason has its own message: a relay pin that is not set.
  Board::flashNew();
  store.load(cfg);
  cfg.shutters[0].relay.downPin = kNoPin;
  ShutterController noPin;
  CHECK(!Device::beginAll(Device::Context{&cfg, &store}));
  noPin.begin(cfg, store);
  gLog = "";
  CHECK(!noPin.command(0, Open, 0, CommandSource::App));
  CHECK(logged("1: ignored open, a relay pin is not set") == 1 && logged("not confirmed") == 0);
}

static void testFactoryReset() {
  printf("Factory reset: polarity kept, both relays off, position unknown\n");
  Board::flashNew();
  Board x;
  setKnown(x, 30);
  Device::haltAll("test");
  Device::eraseAllSaved();
  x.store.erase();
  x.boot();
  CHECK(!x.cfg.shutters[0].relay.upActiveHigh);
  CHECK(x.off(0) && x.off(1) && !x.known(0));
  CHECK(x.cmd(0, Close));
  x.run(100);
  CHECK(x.down(0) && !x.up(0));
}

static void testLevelBeforeOutput() {
  printf("Start: the off level is set before the pin becomes an output\n");
  Board::flashNew();
  for (bool& r : gPinReady) r = false;
  gPin[0] = LOW;  // would switch relay UP of shutter 1 on
  AppConfig cfg;
  ConfigStore store;
  store.load(cfg);
  RelayMotorDriver d;
  d.configure(cfg.shutters[0].relay, 1000, "t");
  // begin() writes the level through the GPIO driver, whatever pinMode did before.
  CHECK(d.begin() && gPin[0] == HIGH && gPin[1] == LOW);
}

static void testLongIdle() {
  printf("After 25, 40, 50 and 100 idle days a command starts at once, and nothing starts later\n");
  for (uint32_t days : {25u, 40u, 50u, 100u}) {
    Board::flashNew();
    Board x;
    setKnown(x, 50);
    for (uint32_t h = 0; h < days * 24; ++h) {
      gNowMs += 3600000u;
      x.pass();
    }
    x.cmd(0, Open);
    x.run(20);
    CHECK(x.up(0));
    x.cmd(0, Stop);
    x.run(20);
    CHECK(x.off(0) && x.idle(0));
  }
  // The same without a single pass in between.
  CHECK(elapsedMs(100, 100 - 3000000000u) == 3000000000u && elapsedMs(100, 160) == 0);
}

static void testReverse() {
  printf("Reversing: a full pause from the real switch-off, position frozen meanwhile\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  x.cmd(0, Open);
  x.run(5000);
  // The main loop took its time stamp, then something blocked for 2 s.
  const uint32_t stale = gNowMs;
  gNowMs += 2000;
  x.cmd(0, Close);
  x.loop(stale);
  CHECK(x.off(0));
  const float at = x.pos(0);
  const uint32_t offAt = gNowMs;
  while (x.off(0) && gNowMs - offAt < 3000) {
    x.run(10);
    if (x.off(0)) CHECK(near(x.pos(0), Shutter::at(0)->model().position(), 0.01f) && x.pos(0) >= at);
  }
  CHECK(x.down(0) && gNowMs - offAt >= 500 && gNowMs - offAt < 600);
  CHECK(near(x.pos(0), 70, 1.0f));  // 7 s of 10 s

  // 58 % while pausing, target 59 %: up, not down.
  setKnown(x, 58);
  x.cmd(0, Stop);
  x.run(1000);
  setKnown(x, 53);
  x.cmd(0, Open);
  x.run(500);
  x.cmd(0, Close);
  x.run(400);
  const float p = x.pos(0);
  CHECK(near(p, 58, 0.7f));
  x.cmd(0, Pos, p + 2);
  x.run(200);
  CHECK(x.up(0) && !x.down(0));
  x.cmd(0, Stop);
}

static void testShortDeadTime() {
  printf("A dead time of 0 in the settings still gives a pause\n");
  Board::flashNew();
  Board x;
  x.cfg.shutters[0].relay.deadTimeMs = 0;
  x.c->applyTiming();
  setKnown(x, 50);
  x.cmd(0, Open);
  x.run(1000);
  x.cmd(0, Close);
  x.run(250);
  CHECK(x.off(0));
  x.run(100);
  CHECK(x.down(0));
}

static void testBlockedLoop() {
  printf("The main loop hangs: the timer switches the relay off, and the model follows\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  x.cmd(0, Open);
  x.run(100);
  CHECK(x.up(0) && gTimers[0]->running);
  gNowMs = static_cast<uint32_t>(gTimers[0]->atUs / 1000) + 1;
  gTimers[0]->running = false;
  gTimers[0]->callback(gTimers[0]->arg);
  CHECK(x.off(0));  // no loop pass was needed
  x.run(20);
  CHECK(x.idle(0) && x.off(0));
  x.run(600);
  x.cmd(0, Close);
  x.run(20);
  CHECK(x.down(0));

  // A start that waited behind a blocked loop does not happen any more.
  x.cmd(0, Open);
  CHECK(x.off(0));
  gNowMs += 10000;
  x.run(1000);
  CHECK(x.off(0) && x.idle(0));
}

static void testRestart() {
  printf("Restart while moving: relays off, position kept; no new movement\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  x.cmd(0, Open);
  x.run(4000);
  gShutdown();
  CHECK(x.off(0));  // esp_restart() from anywhere, e.g. the OTA library

  Board::flashNew();
  Board y;
  setKnown(y, 0);
  y.cmd(0, Open);
  y.run(4000);
  Device::haltAll("update");
  CHECK(y.off(0) && !y.cmd(0, Close) && y.cmd(0, Stop));
  y.run(1000);
  CHECK(y.off(0));
  y.boot();
  CHECK(y.known(0) && near(y.pos(0), 40));
  Device::haltAll("update failed");
  Device::releaseAll();
  CHECK(y.cmd(0, Close));
}

static void testPowerCut() {
  printf("Power cut at 40 %%: nothing moves by itself, Close runs the whole way\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  x.cmd(0, Open);
  x.run(4000);
  x.boot();  // no halt(): the power was gone
  CHECK(!x.known(0) && x.known(1));
  x.run(60000);
  CHECK(x.off(0));
  CHECK(strcmp(Shutter::at(0)->model().stateName(), "stopped") == 0);
  x.cmd(0, Close);
  x.run(12500);
  CHECK(x.down(0) && !x.known(0));  // 10 s + 3 s overrun
  x.run(700);
  CHECK(x.off(0) && x.known(0) && x.pos(0) == 0);
  x.boot();
  CHECK(x.known(0) && x.pos(0) == 0);

  // Stopped on the way: still unknown, also after a restart. Then a new board.
  x.cmd(0, Open);
  x.run(2000);
  x.boot();
  x.cmd(0, Open);
  x.run(3000);
  x.cmd(0, Stop);
  x.run(100);
  CHECK(!x.known(0) && x.off(0));
  Device::haltAll("restart");
  x.boot();
  CHECK(!x.known(0));
  // Reversed on the way: the whole way in the new direction.
  x.cmd(0, Open);
  x.run(3000);
  x.cmd(0, Close);
  x.run(13400);
  CHECK(x.down(0));
  x.run(300);
  CHECK(x.off(0) && x.known(0) && x.pos(0) == 0);
}

static void testSyncToTarget() {
  printf("50 %% while unknown: fully up, then down to 50 %%\n");
  Board::flashNew();
  Board x;  // a new board: nothing stored
  CHECK(!x.known(0));
  x.cmd(0, Pos, 50);
  x.run(12900);
  CHECK(x.up(0));
  x.run(200);
  CHECK(x.off(0) && x.known(0));
  x.run(600);
  CHECK(x.down(0));
  x.run(6000);
  CHECK(x.off(0) && x.idle(0) && near(x.pos(0), 50));
  x.boot();
  CHECK(x.known(0) && near(x.pos(0), 50));
  // STOP on the way ends all of it.
  Board::flashNew();
  Board y;
  y.cmd(0, Pos, 50);
  y.run(5000);
  y.cmd(0, Stop);
  y.run(30000);
  CHECK(y.off(0) && !y.known(0));
}

static void testStorageFails() {
  printf("Flash cannot be written: the buttons still work, saving is tried again\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  Preferences::failWrites() = true;
  CHECK(x.cmd(0, Open));
  x.run(14000);
  CHECK(x.off(0) && x.pos(0) == 100);
  Preferences::failWrites() = false;
  x.run(61000);
  x.boot();
  CHECK(x.known(0) && x.pos(0) == 100);
}

static void testRepeatedCommand() {
  printf("Repeating a command does not extend the run at the end\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  x.cmd(0, Open);
  for (int i = 0; i < 12; ++i) {
    x.run(1000);
    x.cmd(0, Open);
  }
  x.run(1100);
  CHECK(x.off(0));
}

static void testTravelChange() {
  printf("New travel time while moving: used from the next movement on\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0);
  x.cmd(0, Open);
  x.run(4000);
  x.cfg.shutters[0].travelUpMs = 20000;
  x.c->applyTiming();
  x.run(100);
  CHECK(near(x.pos(0), 41));
  x.cmd(0, Stop);
  x.run(1000);
  x.cmd(0, Open);
  x.run(2000);
  CHECK(near(x.pos(0), 51));
}

static void testNotANumber() {
  printf("A position that is not a number moves nothing and is not stored\n");
  Board::flashNew();
  Board x;
  setKnown(x, 50);
  CHECK(!x.cmd(0, Pos, NAN) && !x.cmd(0, Pos, 101) && !x.cmd(0, Pos, -1));
  Shutter::at(0)->calibrate(NAN);
  x.run(700);
  CHECK(x.off(0) && x.pos(0) == 50);
  const float bad = NAN;
  Preferences p;
  p.begin("sc_pos");
  p.putFloat("p0", bad);
  x.boot();
  CHECK(!x.known(0));
}

static void testStopHeld() {
  printf("STOP held: no source can move that shutter\n");
  Board::flashNew();
  Board x;
  setKnown(x, 50, 50);
  const int stop = x.cfg.shutters[0].buttons.stop;
  x.cmd(0, Open);
  x.run(1000);
  x.press(stop);
  x.run(100);
  CHECK(x.off(0));
  for (CommandSource s : {CommandSource::Cloud, CommandSource::App, CommandSource::Mqtt, CommandSource::Serial})
    CHECK(!x.cmd(0, Open, 0, s));
  x.rf(0, x.cfg.shutters[0].rf.up);
  x.c->command(kAllShutters, Open, 0, CommandSource::App);
  x.run(700);
  CHECK(x.off(0) && x.up(1));  // the other shutter is free
  x.press(stop, false);
  x.run(700);
  CHECK(x.off(0));  // nothing was kept for later
  CHECK(x.cmd(0, Close));
  x.run(700);
  CHECK(x.down(0));

  // Held (or shorted) from the start.
  Board::flashNew();
  x.press(stop);
  x.boot();
  CHECK(!x.cmd(0, Open));
  x.run(700);
  CHECK(x.off(0));
}

static void testStopOnce() {
  printf("A STOP button sends one stop, also as part of the Wi-Fi gesture\n");
  Board::flashNew();
  Board x;
  setKnown(x, 50, 50);
  const Buttons& k0 = x.cfg.shutters[0].buttons;
  const Buttons& k1 = x.cfg.shutters[1].buttons;
  x.cmd(0, Open);
  x.cmd(1, Close);
  x.run(1000);
  gLog = "";
  uint32_t n = Shutter::at(0)->stopCount();
  x.press(k0.stop);
  x.run(300);
  CHECK(x.off(0) && x.down(1));
  CHECK(logged("1: stop (button)") == 1 && logged("2: stop") == 0 && Shutter::at(0)->stopCount() == n + 1);
  x.press(k0.stop, false);
  x.run(100);
  x.press(k0.stop);  // the next press counts again
  x.run(100);
  CHECK(logged("1: stop (button)") == 2);
  x.press(k0.stop, false);
  x.run(700);

  for (uint32_t gap : {0u, 200u}) {  // together, and one after the other
    setKnown(x, 50, 50);
    CHECK(x.cmd(0, Open) && x.cmd(1, Open));
    x.run(1000);
    CHECK(x.up(0) && x.up(1));
    gLog = "";
    x.press(k0.stop);
    x.run(gap);
    x.press(k1.stop);
    x.run(300);
    CHECK(x.off(0) && x.off(1));
    CHECK(logged("1: stop (button)") == 1 && logged("2: stop (button)") == 1 && logged("Pairing buttons") == 1);
    x.press(k0.stop, false);
    x.press(k1.stop, false);
    x.run(700);
  }

  // UP and DOWN hold the shutter already: a STOP press still counts.
  x.press(k0.up);
  x.press(k0.down);
  x.run(100);
  n = Shutter::at(0)->stopCount();
  x.press(k0.stop);
  x.run(100);
  CHECK(x.off(0) && Shutter::at(0)->stopCount() == n + 1);
}

static void testUpAndDown() {
  printf("UP and DOWN together: stop until both are released\n");
  Board::flashNew();
  Board x;
  setKnown(x, 50, 50);
  const Buttons& k = x.cfg.shutters[0].buttons;
  gLog = "";
  x.press(k.up);
  x.press(k.down);
  x.run(1000);
  CHECK(x.off(0));
  // The log names the real reason, not a STOP button that nobody touched.
  CHECK(!x.cmd(0, Open));
  CHECK(strstr(gLog.c_str(), "ignored: UP and DOWN of shutter 1 held"));
  CHECK(strstr(gLog.c_str(), "STOP, or UP and DOWN together"));
  CHECK(!strstr(gLog.c_str(), "STOP of shutter 1 held"));
  x.press(k.up, false);
  x.run(1000);
  CHECK(x.off(0) && !x.cmd(0, Open));  // DOWN is still held
  x.press(k.down, false);
  x.run(100);
  x.press(k.down);
  x.run(700);
  CHECK(x.down(0));
  x.press(k.up);  // the second one later: stops a running shutter
  x.run(100);
  CHECK(x.off(0));
  x.press(k.up, false);
  x.press(k.down, false);
  x.run(100);

  // UP shorted from the start: DOWN still works.
  x.press(k.up);
  x.boot();
  x.press(k.down);
  x.run(700);
  CHECK(x.down(0));
}

static void testLongPress() {
  printf("Long press for all shutters: ended by any STOP\n");
  for (int how = 0; how < 3; ++how) {
    Board::flashNew();
    Board x;
    x.cfg.buttons.longPressAll = true;
    x.b->setTiming(x.cfg.buttons);
    setKnown(x, 50, 50);
    const Buttons& k = x.cfg.shutters[0].buttons;
    x.press(k.up);
    x.run(300);
    CHECK(x.up(0));
    if (how == 1) {
      x.press(k.stop);
      x.run(100);
      x.press(k.stop, false);
    }
    if (how == 2) x.cmd(0, Stop);
    x.run(x.cfg.buttons.longPressMs + 500);
    CHECK(x.up(1) == (how == 0));
    CHECK(x.up(0) == (how == 0));
  }
}

static void testLearn() {
  printf("Learning a remote button: a known STOP still stops and is never learned as UP\n");
  Board::flashNew();
  Board x;
  setKnown(x, 0, 0);
  const RemoteCodes r0 = x.cfg.shutters[0].rf;
  const RemoteCodes r1 = x.cfg.shutters[1].rf;
  x.cmd(0, Open);
  x.run(1000);
  x.c->startLearn(1, MotorCommand::Up, gNowMs);
  x.rf(0, r0.stop);
  x.rf(0, r0.stopRelease);
  x.run(5000);
  CHECK(x.off(0));
  CHECK(x.c->learnStatus().active && x.cfg.shutters[1].rf.up == r1.up);
  x.rf(0, 0x77);
  x.rf(0, 0x78);
  CHECK(!x.c->learnStatus().active && x.cfg.shutters[1].rf.up == 0x77);
  CHECK(x.cfg.shutters[1].rf.remoteId == r0.remoteId);

  // Codes that contradict each other in the settings: STOP wins and moves nothing.
  x.cfg.shutters[1].rf.up = r0.stop;
  x.rf(0, r0.stop);
  x.run(1000);
  CHECK(x.off(0) && x.off(1));

  // Not saved: not used either.
  const int16_t before = x.cfg.shutters[0].rf.up;
  x.c->startLearn(0, MotorCommand::Up, gNowMs);
  Preferences::failWrites() = true;
  x.rf(0, 0x66);
  x.rf(0, 0x67);
  Preferences::failWrites() = false;
  CHECK(!x.c->learnStatus().active && x.cfg.shutters[0].rf.up == before);

  // Swapped UP and DOWN can still be corrected.
  x.c->startLearn(0, MotorCommand::Up, gNowMs);
  x.rf(0, r0.down);
  x.rf(0, r0.downRelease);
  CHECK(x.cfg.shutters[0].rf.up == r0.down);
}

static void testDeviceList() {
  printf("The list of devices: in the order of the lines, whatever their numbers\n");
  gDevices.clear();
  CHECK(!Device::first() && Device::highestNumber() == 0 && Device::beginAll(Device::Context{}));
  {
    Shutter c(8, {6, 7}), a(1, {0, 1}), b(3, {10, 11});
    Shutter twice(3, {4, 5}), zero(0, {4, 5}), over(kMaxDevices + 1, {4, 5});  // not used
    CHECK(Device::first() == &c && c.next() == &a && a.next() == &b && !b.next());
    CHECK(Device::highestNumber() == 8 && Shutter::at(2) == &b && Device::find(3) == &b);
    for (int i : {-1, 1, 8, 9, 258}) CHECK(!Shutter::at(i));
    AppConfig cfg;
    ConfigStore store;
    Preferences::store().clear();
    store.load(cfg);
    gLog = "";
    CHECK(!Device::beginAll(Device::Context{&cfg, &store}));
    CHECK(logged("A device with the number 3") == 1 && logged("number 0") == 1 && logged("number 23") == 1);
    CHECK(cfg.shutters[2].relay.upPin == 10 && cfg.shutters[2].buttons.stop == kNoPin);
  }
  CHECK(!Device::first());  // gone with their objects
}

// The numbers of the devices as the app, the server and the console get them.
static std::vector<int> listed() {
  std::vector<int> n;
  for (const Device* d = Device::first(); d; d = d->next()) n.push_back(d->capability() == Capability::OnOff ? -d->number() : d->number());
  return n;
}

static void testOrder() {
  printf("Shutters and lights: always in the order of the lines\n");
  const Line a = k1, b = light(3, 6), c = k2;
  using L = std::vector<int>;  // a light is negative
  const struct {
    std::vector<Line> lines;
    L want;
  } cases[] = {{{a, b, c}, {1, -3, 2}}, {{b, a, c}, {-3, 1, 2}},           {{c, b, a}, {2, -3, 1}},
               {{b}, {-3}},             {{light(2, 0), light(1, 1)}, {-2, -1}}, {{c, a}, {2, 1}}};
  for (const auto& t : cases) {
    gSketch = t.lines;
    Board::flashNew();
    Board x;
    CHECK(x.ok && listed() == t.want);
    x.boot();  // with stored settings
    CHECK(x.ok && listed() == t.want);
  }
  // A line that cannot be used (its pin is taken) leaves a hole, the others keep their order.
  gSketch = {c, light(4, 10), b, a};
  Board::flashNew();
  Board x;
  CHECK(!x.ok && listed() == (L{2, -3, 1}));
  gSketch = {k1, k2};
}

static void testLight() {
  printf("A light between two shutters: button, commands, restart, and it leaves the shutters alone\n");
  gSketch = {k1, light(3, 6, 7), k2};
  Board::flashNew();
  gPin[6] = HIGH;  // on, as after a crash
  Board x;
  Light& l = *Light::at(2);
  CHECK(x.ok && !l.on() && gPin[6] == LOW && !Shutter::at(2) && !Light::at(0) && !Light::at(9));
  auto state = [&] {
    ChannelState s;
    l.state(s);
    return s;
  };
  CHECK(state().capability == Capability::OnOff && !strcmp(state().name, "Light 3") && !state().on);

  uint32_t rev = state().revision;
  CHECK(l.command(DeviceAction::On, 0, CommandSource::App) && gPin[6] == HIGH && state().on);
  CHECK(state().revision != rev && state().lastSource == CommandSource::App);
  rev = state().revision;
  CHECK(l.command(DeviceAction::On, 0, CommandSource::Cloud) && gPin[6] == HIGH && state().revision == rev);
  CHECK(l.command(DeviceAction::Off, 0, CommandSource::Mqtt) && gPin[6] == LOW && !state().on);

  // The button: once for each press, however long, and not for a spike.
  x.press(7);
  x.run(20);
  x.press(7, false);
  x.run(200);
  CHECK(!l.on());
  x.press(7);
  x.run(100);
  CHECK(l.on() && gPin[6] == HIGH && state().lastSource == CommandSource::Button);
  x.run(20000);
  CHECK(l.on());
  x.press(7, false);
  x.run(100);
  CHECK(l.on());
  x.press(7);
  x.run(100);
  CHECK(!l.on() && gPin[6] == LOW);
  x.press(7, false);
  x.run(100);

  // Not the actions of a shutter, and the other way round.
  for (DeviceAction a : {Open, Close, Stop, Pos}) CHECK(!l.command(a, 50, CommandSource::App));
  setKnown(x, 50, 50);
  CHECK(!x.cmd(0, DeviceAction::On) && !x.cmd(1, DeviceAction::Off) && !x.cmd(2, Open) && x.idle(0) && x.off(0));
  // "All shutters" does not touch it, and it does not stop them.
  l.command(DeviceAction::On, 0, CommandSource::App);
  CHECK(x.c->command(kAllShutters, Close, 0, CommandSource::App));
  x.run(700);
  CHECK(x.down(0) && x.down(1) && l.on());
  x.press(7);
  x.run(100);
  CHECK(x.down(0) && x.down(1) && !l.on());
  x.press(7, false);
  x.run(100);
  CHECK(x.c->command(kAllShutters, Stop, 0, CommandSource::App) && !x.c->command(kAllShutters, DeviceAction::On, 0, CommandSource::App));

  // About to restart: no new command, and it does not flicker. After the start it is off.
  l.command(DeviceAction::On, 0, CommandSource::App);
  Device::haltAll("test");
  CHECK(!l.command(DeviceAction::Off, 0, CommandSource::App) && gPin[6] == HIGH);
  Device::releaseAll();
  CHECK(l.command(DeviceAction::On, 0, CommandSource::App));
  x.press(7);  // held during the start (or shorted): nothing until it was released
  x.boot();
  x.run(5000);
  CHECK(!Light::at(2)->on() && gPin[6] == LOW && logged("GPIO 7 reads pressed at startup") > 0);
  x.press(7, false);
  x.run(100);
  CHECK(!Light::at(2)->on());
  x.press(7);
  x.run(100);
  CHECK(Light::at(2)->on());
  x.press(7, false);
  gSketch = {k1, k2};
}

static StopGesture::Event hold(Board& x, std::vector<int> pins, uint32_t ms);

static void testLightPins() {
  printf("A light: low-level relay, unknown wiring, pins of the Pairing line\n");
  using Ev = StopGesture::Event;
  gSketch = {light(1, 6, 7), light(2, 15)};  // a board with lights only
  gPairingLines = {{7}};
  Preferences::store().clear();
  for (int& p : gPin) p = HIGH;
  gPin[6] = gPin[15] = 7;
  Board x;
  Light* l = Light::at(0);
  CHECK(!x.ok && !l->command(DeviceAction::On, 0, CommandSource::App) && logged("1: ignored on (app), the wiring is not confirmed") == 1);
  x.press(7);
  x.run(100);
  x.press(7, false);
  x.run(100);
  CHECK(!l->on() && gPin[6] == 7 && gPin[15] == 7);  // the pins are not touched
  x.cfg.lights[0].relayActiveHigh = false;
  CHECK(x.store.confirmWiring(x.cfg));
  for (bool& r : gPinReady) r = false;
  x.boot();
  l = Light::at(0);
  CHECK(x.ok && x.pairingOk && gPin[6] == HIGH && gPin[15] == LOW);  // both off
  CHECK(l->command(DeviceAction::On, 0, CommandSource::App) && gPin[6] == LOW && gPin[15] == LOW);
  CHECK(l->command(DeviceAction::Off, 0, CommandSource::App) && gPin[6] == HIGH);
  CHECK(!x.c->command(kAllShutters, Open, 0, CommandSource::App));  // there are none

  // Its button starts the Wi-Fi setup, and still switches it once.
  CHECK(hold(x, {7}, 5500) == Ev::StartSmartConfig && l->on());
  CHECK(hold(x, {7}, 10500) == Ev::StartSoftAp && !l->on());
  // Its relay must never become a button.
  gPairingLines = {{15}};
  gLog = "";
  x.boot();
  CHECK(x.ok && !x.pairingOk && logged("GPIO 15 switches a relay") == 1 && gPin[15] == LOW);
  gPairingLines = {{19, 22}};
  gSketch = {k1, k2};
}

// The settings change at once, the pins only with the restart that follows 1.5 s later.
static void testNewPinsBeforeRestart() {
  printf("New pins of a light do nothing before the restart: they can still belong to a motor\n");
  gSketch = {k1, light(3, 6, 7), k2};
  Board::flashNew();
  Board x;
  Light& l = *Light::at(2);
  setKnown(x, 50, 50);
  x.cmd(1, Close);
  x.run(700);
  CHECK(x.down(1));
  LightConfig& c = x.cfg.lights[2];
  strlcpy(c.name, "Lamp", sizeof(c.name));
  c.relayPin = k2.relays.up;
  c.buttonPin = 15;  // not an input yet: it reads LOW
  gPin[15] = LOW;
  x.run(500);
  CHECK(!l.on());
  CHECK(l.command(DeviceAction::On, 0, CommandSource::App) && gPin[6] == HIGH);
  CHECK(gPin[k2.relays.up] == LOW && x.down(1));
  x.press(7);
  x.run(100);
  CHECK(!l.on() && gPin[6] == LOW && gPin[k2.relays.up] == LOW);
  x.press(7, false);
  x.run(100);
  // The same for the polarity: "off" must switch it off.
  CHECK(l.command(DeviceAction::On, 0, CommandSource::App));
  c.relayActiveHigh = false;
  CHECK(l.command(DeviceAction::Off, 0, CommandSource::App) && gPin[6] == LOW);
  ChannelState s;
  l.state(s);
  CHECK(!strcmp(s.name, "Lamp"));
  gPin[15] = HIGH;
  gSketch = {k1, k2};
}

static void testTopics() {
  printf("MQTT topics: the kind and the number must both be right\n");
  gDevices.clear();
  Shutter s(2, {0, 1});
  Light l(12, Relay{6});
  const char* rest = nullptr;
  CHECK(Device::ofTopic("shutter2/set", rest) == &s && !strcmp(rest, "set"));
  CHECK(Device::ofTopic("light12/set", rest) == &l && !strcmp(rest, "set"));
  CHECK(Device::ofTopic("shutter2/set_position", rest) == &s && !strcmp(rest, "set_position"));
  for (const char* bad : {"shutter12/set", "light2/set", "light1/set", "light/set", "light12", "light12set", "light-12/set",
                          "light012/set", "light 12/set", "light4294967308/set", "shutter0/set", "settings/set", "cmd", ""})
    CHECK(!Device::ofTopic(bad, rest));
}

static StopGesture::Event hold(Board& x, std::vector<int> pins, uint32_t ms) {
  for (int p : pins) x.press(p);
  x.run(ms);
  for (int p : pins) x.press(p, false);
  x.run(100);
  return x.b->takeGestureEvent();
}

static void testOneShutter() {
  printf("A single shutter: everything works, its STOP button alone starts the Wi-Fi setup\n");
  using Ev = StopGesture::Event;
  gSketch = {k1};
  gPairingLines = {{19}};
  Board::flashNew();
  Board x;
  CHECK(x.ok && x.pairingOk && !Shutter::at(1));
  setKnown(x, 0);
  CHECK(x.cmd(0, Open) && !x.cmd(1, Open));
  x.run(1000);
  CHECK(x.up(0));
  gLog = "";
  CHECK(hold(x, {19}, 1000) == Ev::None && x.off(0));  // a normal STOP
  CHECK(logged("Pairing button") == 0 && logged("1: stop (button)") == 1);
  CHECK(hold(x, {19}, 5500) == Ev::StartSmartConfig);
  CHECK(hold(x, {19}, 10500) == Ev::StartSoftAp);
  CHECK(x.off(0));
  CHECK(x.c->command(kAllShutters, Open, 0, CommandSource::App));
  x.run(700);
  CHECK(x.up(0));
  x.boot();
  CHECK(!x.known(0));
  gSketch = {k1, k2};
  gPairingLines = {{19, 22}};
}

static void testMoreShutters() {
  printf("Three shutters with a number missing: each on its own, the two chosen STOP buttons are the gesture\n");
  using Ev = StopGesture::Event;
  Line five = k3;
  five.number = 5;
  gSketch = {five, k2, k1};
  gPairingLines = {{22, 4}};
  Board::flashNew();
  Board x;
  CHECK(x.ok && Device::highestNumber() == 5);
  for (int i : {0, 1, 4}) Shutter::at(i)->calibrate(50);
  x.press(3);  // UP of shutter 5
  x.run(100);
  CHECK(x.up(4) && x.off(0) && x.off(1));
  x.press(3, false);
  CHECK(x.c->command(kAllShutters, Close, 0, CommandSource::App));
  x.run(700);
  CHECK(x.down(0) && x.down(1) && x.down(4));
  CHECK(hold(x, {4}, 500) == Ev::None && x.off(4) && x.down(0) && x.down(1));
  CHECK(hold(x, {4}, 11000) == Ev::None);  // one of the two
  CHECK(hold(x, {19, 4}, 11000) == Ev::None);  // a STOP button that is not in the Pairing line
  CHECK(hold(x, {22, 4}, 5500) == Ev::StartSmartConfig);
  CHECK(hold(x, {19, 22, 4}, 10500) == Ev::StartSoftAp);
  CHECK(x.off(0) && x.off(1));
  gPairingLines = {{19, 22}};

  // The position goes with the number, not with the order of the lines.
  x.run(20000);
  Shutter::at(4)->calibrate(70);
  Shutter::at(1)->calibrate(20);
  gSketch = {k1, k2, five};
  x.boot();
  CHECK(x.known(4) && near(x.pos(4), 70) && near(x.pos(1), 20));
  // A shutter that was taken out does not come back with an old position.
  gSketch = {k1, k2};
  x.boot();
  gSketch = {k1, k2, five};
  x.boot();
  CHECK(!x.known(4) && near(x.pos(1), 20));
  gSketch = {k1, k2};
}

static void testPairingLine() {
  printf("The Pairing line: a button of its own, BOOT, no shutters, no line, pins that cannot be used\n");
  using Ev = StopGesture::Event;
  {  // A button of its own: the STOP buttons only stop.
    gPairingLines = {{15}};
    Board::flashNew();
    Board x;
    CHECK(x.pairingOk);
    CHECK(hold(x, {19, 22}, 11000) == Ev::None);
    CHECK(x.cmd(0, Open));
    x.run(700);
    CHECK(hold(x, {15}, 4000) == Ev::None && x.up(0));  // and this one stops nothing
    CHECK(hold(x, {15}, 5500) == Ev::StartSmartConfig);
    CHECK(hold(x, {15}, 10500) == Ev::StartSoftAp);
    x.press(15);  // held (or shorted) from the start: nothing until it was released
    x.boot();
    x.run(12000);
    CHECK(x.b->takeGestureEvent() == Ev::None);
    x.press(15, false);
    x.run(100);
    CHECK(hold(x, {15}, 5500) == Ev::StartSmartConfig);
  }
  {  // A board without a single shutter.
    gSketch = {};
    Board::flashNew();
    Board x;
    CHECK(x.pairingOk && !Device::first());
    CHECK(hold(x, {15}, 5500) == Ev::StartSmartConfig);
    gSketch = {k1, k2};
  }
  {  // The BOOT button: 10 s is the factory reset, not AP mode on top of it.
    gPairingLines = {{9}};
    Board::flashNew();
    Board x;
    CHECK(x.pairingOk);
    CHECK(hold(x, {9}, 5500) == Ev::StartSmartConfig && !x.b->takeFactoryResetRequest());
    CHECK(hold(x, {9}, 10500) == Ev::None && x.b->takeFactoryResetRequest());
  }
  {  // No line: no gesture, and that is not a fault.
    gPairingLines = {};
    Board::flashNew();
    gLog = "";
    Board x;
    CHECK(x.pairingOk && logged("No Pairing line") == 1);
    CHECK(hold(x, {19, 22}, 11000) == Ev::None);
  }
  // Pins that cannot be used: no gesture at all, also not with the other one alone.
  const struct {
    std::vector<int8_t> line;
    const char* why;
  } bad[] = {{{19, 10}, "GPIO 10 switches a relay"},   {{18}, "GPIO 18 is an UP or DOWN button"},
             {{19, 23}, "GPIO 23 is an UP or DOWN button"}, {{2}, "GPIO 2 is the 433 MHz receiver"},
             {{12, 19}, "GPIO 12 is the native USB port"},  {{40}, "GPIO 40 does not exist"}};
  for (const auto& t : bad) {
    gPairingLines = {t.line};
    Board::flashNew();
    gLog = "";
    Board x;
    CHECK(x.ok && !x.pairingOk && logged(t.why) == 1);
    CHECK(x.cmd(0, Open) && x.cmd(1, Open));  // the shutters work
    x.run(700);
    CHECK(x.up(0) && x.up(1));
    CHECK(hold(x, {19}, 11000) == Ev::None && x.off(0));
  }
  {  // A relay whose wiring is not confirmed yet: its pin is left alone as well.
    gPairingLines = {{6}};
    gSketch = {k1, k2, k3};
    Preferences::store().clear();
    for (int p : {0, 1, 6, 7, 10, 11}) gPin[p] = 7;
    gPinReady[6] = false;
    Board x;
    CHECK(!x.pairingOk && !gPinReady[6]);
    gSketch = {k1, k2};
  }
  {  // Two lines: the first counts.
    gPairingLines = {{19}, {22}};
    Board::flashNew();
    Board x;
    CHECK(!x.pairingOk);
    CHECK(hold(x, {22}, 5500) == Ev::None && hold(x, {19}, 5500) == Ev::StartSmartConfig);
  }
  gPairingLines = {{19, 22}};
}

// A shutter with UP and DOWN only (Buttons{21, 23}).
static void testWithoutStop() {
  printf("No STOP button: UP and DOWN also stop, and both together never move it\n");
  using Ev = StopGesture::Event;
  const Line two{2, {10, 11}, {21, 23}};
  CHECK(two.buttons.up == 21 && two.buttons.stop == kNoPin && two.buttons.down == 23);
  const int UP = 21, DOWN = 23;
  gSketch = {k1, two};
  gPairingLines = {{21, 23}};
  auto tap = [](Board& x, int pin) {
    x.press(pin);
    x.run(150);
    x.press(pin, false);
    x.run(100);
  };
  // Runs and checks every pass; the log also shows a start that a pass would miss.
  auto still = [](Board& x, uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      x.run(10);
      if (!x.off(1)) return false;
    }
    return logged("shutter 2: open") + logged("shutter 2: close") + logged("2: open (") + logged("2: close (") == 0;
  };
  {
    Board::flashNew();
    Board x;
    CHECK(x.ok && x.pairingOk);
    setKnown(x, 50, 50);
    // UP starts it (on the release), UP again stops it at once and it stays there.
    x.press(UP);
    x.run(300);
    CHECK(x.off(1));
    x.press(UP, false);
    x.run(100);
    CHECK(x.up(1));
    x.press(UP);
    x.run(60);
    CHECK(x.off(1));
    x.press(UP, false);
    x.run(1500);
    CHECK(x.off(1) && x.idle(1));
    // The same with DOWN.
    tap(x, DOWN);
    CHECK(x.down(1));
    tap(x, DOWN);
    x.run(1500);
    CHECK(x.off(1) && x.idle(1));
    // The other button reverses: off at the press, the full pause, then the other way.
    tap(x, UP);
    x.run(600);
    CHECK(x.up(1));
    x.press(DOWN);
    x.run(60);
    CHECK(x.off(1));
    x.press(DOWN, false);
    x.run(700);
    CHECK(x.down(1));
    tap(x, UP);
    x.run(700);
    CHECK(x.up(1));
    // Also a movement from the app is stopped or reversed.
    x.cmd(1, Close);
    x.run(700);
    CHECK(x.down(1));
    tap(x, DOWN);
    x.run(1000);
    CHECK(x.off(1));
    x.cmd(1, Pos, 90);
    x.run(700);
    tap(x, UP);
    x.run(1000);
    CHECK(x.off(1));
    // Stopped by the app while the button is down: nothing starts at the release.
    x.press(UP);
    x.run(200);
    x.cmd(1, Stop);
    x.press(UP, false);
    x.run(1000);
    CHECK(x.off(1));
    // To the end, and UP there does nothing.
    tap(x, UP);
    x.run(20000);
    CHECK(x.off(1) && near(x.pos(1), 100));
    tap(x, UP);
    CHECK(x.off(1));
    // The other shutter still has its STOP and starts at the press.
    x.press(18);
    x.run(100);
    CHECK(x.up(0));
    x.press(18, false);
    tap(x, 19);
    CHECK(x.off(0));
  }
  // Both together: no movement, whichever comes first and however late the second comes,
  // and whichever is let go first. The hold time decides about the Wi-Fi setup.
  const struct {
    uint32_t ms;
    Ev event;
  } holds[] = {{300, Ev::None}, {4000, Ev::None}, {5500, Ev::StartSmartConfig}, {10500, Ev::StartSoftAp}, {20000, Ev::StartSoftAp}};
  for (const auto& h : holds) {
    for (uint32_t gap : {0u, 10u, 50u, 300u, 3000u}) {
      for (int order = 0; order < 4; ++order) {
        const int first = order & 1 ? DOWN : UP, second = order & 1 ? UP : DOWN;
        Board::flashNew();
        Board x;
        setKnown(x, 50, 50);
        gLog = "";
        x.press(first);
        if (gap) CHECK(still(x, gap));
        x.press(second);
        CHECK(still(x, h.ms));
        CHECK(h.ms < 1000 || !x.cmd(1, Open));  // nobody else moves it either
        gLog = "";
        x.press(order & 2 ? first : second, false);
        CHECK(still(x, 700) && !x.cmd(1, Close));
        gLog = "";
        x.press(order & 2 ? second : first, false);
        CHECK(still(x, 3000));
        CHECK(x.b->takeGestureEvent() == h.event);
        CHECK(x.idle(1) && x.pos(1) == 50.0f);
        tap(x, UP);  // and then it works as before
        CHECK(x.up(1));
      }
    }
  }
  {  // 2 s end a running setup, and that does not move it either.
    Board::flashNew();
    Board x;
    setKnown(x, 50, 50);
    x.settingUp = true;
    for (uint32_t gap : {0u, 500u}) {
      gLog = "";
      x.press(DOWN);
      if (gap) CHECK(still(x, gap));
      x.press(UP);
      CHECK(still(x, 1900) && x.b->takeGestureEvent() == Ev::None);
      CHECK(still(x, 300) && x.b->takeGestureEvent() == Ev::Cancel);
      x.press(UP, false);
      x.press(DOWN, false);
      CHECK(still(x, 3000) && x.b->takeGestureEvent() == Ev::None && x.pos(1) == 50.0f);
    }
    tap(x, UP);  // a single button only does its job
    CHECK(x.up(1) && x.b->takeGestureEvent() == Ev::None);
  }
  {  // Both while it moves: it stops at the first one and stays there.
    Board::flashNew();
    Board x;
    setKnown(x, 50, 50);
    for (int first : {UP, DOWN}) {
      x.cmd(1, Open);
      x.run(700);
      CHECK(x.up(1));
      x.press(first);
      x.run(50);
      CHECK(x.off(1));
      gLog = "";
      x.press(first == UP ? DOWN : UP);
      CHECK(still(x, 6000));
      x.press(UP, false);
      x.press(DOWN, false);
      CHECK(still(x, 3000) && x.b->takeGestureEvent() == Ev::StartSmartConfig);
    }
    // One let go in the same moment as the other goes down: the second one decides.
    gLog = "";
    x.press(UP);
    CHECK(still(x, 200));
    x.press(UP, false);
    x.press(DOWN);
    CHECK(still(x, 500));
    x.press(DOWN, false);
    x.run(700);
    CHECK(x.down(1));
  }
  {  // Long press for all: a pair moves nobody, a press that stops moves nobody.
    Board::flashNew();
    Board x;
    x.cfg.buttons.longPressAll = true;
    x.b->setTiming(x.cfg.buttons);
    setKnown(x, 50, 50);
    CHECK(hold(x, {UP, DOWN}, 6000) == Ev::StartSmartConfig && x.off(0) && x.off(1));
    tap(x, UP);
    x.run(700);
    hold(x, {UP}, 3000);
    CHECK(x.off(0) && x.off(1));
    x.press(UP);
    x.run(3000);
    CHECK(x.up(0) && x.off(1));  // its own shutter waits for the release
    x.press(UP, false);
    x.run(100);
    CHECK(x.up(1));
  }
  {  // Its wiring is not confirmed yet: the pair still moves nobody else, and still pairs.
    Board::flashNew();
    Board x;
    gSketch = {k1, Line{2, {6, 7}, two.buttons}};
    gPin[6] = gPin[7] = 7;
    x.boot();
    CHECK(!x.ok && x.pairingOk);
    x.cfg.buttons.longPressAll = true;
    x.b->setTiming(x.cfg.buttons);
    setKnown(x, 50, 50);
    x.press(UP);
    x.run(300);
    CHECK(hold(x, {UP, DOWN}, 6000) == Ev::StartSmartConfig);
    CHECK(x.off(0) && x.pos(0) == 50.0f && gPin[6] == 7 && gPin[7] == 7);
    gSketch = {k1, two};
  }
  {  // Held (or shorted) from the start: ignored until it was released.
    Board::flashNew();
    Board x;
    setKnown(x, 50, 50);
    x.press(UP);
    x.boot();
    tap(x, DOWN);
    CHECK(x.down(1));
    tap(x, DOWN);
    x.run(700);
    gLog = "";
    x.press(UP, false);
    CHECK(still(x, 1000));
  }
  // For the pairing only both of the same shutter, and not when it has a STOP button.
  const struct {
    Line second;
    std::vector<int8_t> line;
    bool ok;
  } lines[] = {{two, {23, 21}, true},      {two, {21}, false},         {two, {23}, false},
               {two, {21, 19}, false},     {two, {19, 23}, false},     {two, {21, 21}, false},
               {two, {21, 20}, false},     {two, {19, 22}, true},      {k2, {21, 23}, false}};
  for (const auto& l : lines) {
    gSketch = {k1, l.second};
    gPairingLines = {l.line};
    Board::flashNew();
    Board x;
    CHECK(x.ok && x.pairingOk == l.ok);
  }
  // The line in the sketch was changed from three buttons to two: the new one counts.
  gPairingLines = {{21, 23}};
  gSketch = {k1, k2};
  Board::flashNew();
  Board x;
  gSketch = {k1, two};
  x.boot();
  CHECK(x.ok && x.pairingOk && x.cfg.shutters[1].buttons == two.buttons);
  setKnown(x, 50, 50);
  tap(x, UP);
  CHECK(x.up(1));
  gSketch = {k1, k2};
  gPairingLines = {{19, 22}};
}

static void testChangedPins() {
  printf("New relay pins in the sketch: only that shutter waits for the confirmation\n");
  gSketch = {k1, k2};
  Board::flashNew();
  Board x;
  setKnown(x, 50, 50);
  Line moved = k2;
  moved.relays = {6, 7};
  gSketch = {k1, moved};
  gPin[6] = gPin[7] = 7;
  gPin[10] = gPin[11] = 7;
  x.boot();
  CHECK(!x.ok && !x.cmd(1, Open) && x.cmd(0, Open));
  x.c->command(kAllShutters, Close, 0, CommandSource::App);
  x.press(23);
  x.run(2000);
  x.press(23, false);
  CHECK(x.down(0));
  for (int p : {6, 7, 10, 11}) CHECK(gPin[p] == 7);  // neither the new nor the old ones
  CHECK(x.store.confirmWiring(x.cfg));
  x.boot();
  CHECK(x.ok && x.cmd(1, Open));
  x.run(100);
  CHECK(gPin[6] == HIGH && gPin[7] == LOW && gPin[10] == 7);

  // A pin that is taken: that shutter is left out, and says so.
  Line wrong = k3;
  wrong.relays = {19, 15};
  gSketch = {k1, k2, wrong};
  Board::flashNew();
  gLog = "";
  Board y;
  CHECK(!y.ok && !Shutter::at(2) && Device::highestNumber() == 2 && logged("Shutter 3 is not used") > 0);
  CHECK(y.cmd(0, Open) && y.cmd(1, Open));
  gSketch = {k1, k2};
}

// Any order of commands with any pauses: never both relays, and always a full
// pause between the directions. pass() checks the first, this the second.
static void testRandom(const Line& second) {
  printf("200000 random steps on both shutters%s\n", second.buttons.stop == kNoPin ? ", the second one without STOP" : "");
  gSketch = {k1, second};
  Board::flashNew();
  Board x;
  uint32_t seed = 12345;
  auto rnd = [&seed](uint32_t n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
  };
  int last[2] = {};
  uint32_t offAt[2] = {};
  bool wasOn[2] = {};
  int moves = 0;
  uint32_t bothSince[2] = {}, bothPasses[2] = {};
  gNowMs = 0xFFFFFFFFu - 500000;  // crosses the millis() wrap
  x.boot();
  // Called after every single action, so that a switch-off gets its real time.
  auto observe = [&] {
    for (int i = 0; i < 2; ++i) {
      const int dir = x.up(i) ? 1 : x.down(i) ? -1 : 0;
      CHECK(!(x.up(i) && x.down(i)));
      if (dir == 0 && wasOn[i]) offAt[i] = gNowMs;
      if (dir != 0) {
        if (!wasOn[i] && last[i] == -dir) CHECK(gNowMs - offAt[i] >= 500);
        if (wasOn[i]) CHECK(last[i] == dir);  // never from one direction straight to the other
        last[i] = dir;
        ++moves;
      }
      wasOn[i] = dir != 0;
      const Buttons& k = x.cfg.shutters[i].buttons;
      if (gPin[k.up] == HIGH || gPin[k.down] == HIGH) bothPasses[i] = 0;
      else if (bothPasses[i]++ == 0) bothSince[i] = gNowMs;
      else if (bothPasses[i] > 20 && gNowMs - bothSince[i] > 300) CHECK(dir == 0);  // UP and DOWN held
    }
  };
  for (int n = 0; n < 200000; ++n) {
    if (rnd(20) == 0) {
      const uint32_t a = rnd(4);
      x.cmd(static_cast<int>(rnd(2)), a == 0 ? Open : a == 1 ? Close : a == 2 ? Stop : Pos, static_cast<float>(rnd(101)));
      observe();
    }
    if (rnd(50) == 0) {
      const Buttons& k = x.cfg.shutters[rnd(2)].buttons;
      const int8_t pins[] = {k.up, k.stop, k.down};
      const int8_t pin = pins[rnd(3)];
      const bool on = rnd(3) == 0;
      if (pin != kNoPin) x.press(pin, on);
    }
    const uint32_t stale = gNowMs;
    gNowMs += rnd(200) == 0 ? rnd(3000) : 1 + rnd(30);
    const uint32_t passed = rnd(2) ? stale : gNowMs;  // the loop's time stamp may be old
    x.b->loop(passed);
    observe();
    x.loop(passed);
    observe();
    if (gFailures > 20) return;
  }
  CHECK(moves > 20000);  // the test really moved something
  gSketch = {k1, k2};
}

int main() {
  testDeviceList();
  testTopics();
  testOrder();
  testLight();
  testNewPinsBeforeRestart();
  testLightPins();
  testOneShutter();
  testMoreShutters();
  testPairingLine();
  testWithoutStop();
  testChangedPins();
  testUnknownWiring();
  testFactoryReset();
  testLevelBeforeOutput();
  testLongIdle();
  testReverse();
  testShortDeadTime();
  testBlockedLoop();
  testRestart();
  testPowerCut();
  testSyncToTarget();
  testStorageFails();
  testRepeatedCommand();
  testTravelChange();
  testNotANumber();
  testStopHeld();
  testStopOnce();
  testUpAndDown();
  testLongPress();
  testLearn();
  testRandom(k2);
  testRandom(Line{2, k2.relays, {21, 23}});
  if (gFailures) {
    printf("\n%d check(s) FAILED\n", gFailures);
    return 1;
  }
  printf("\nAll board tests passed\n");
  return 0;
}
