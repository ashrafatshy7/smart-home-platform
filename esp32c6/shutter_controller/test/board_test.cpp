// Host test of the whole movement path with the real code: buttons, controller,
// position model and relay driver on a simulated board (clock, pins, flash,
// timers). Every scenario is a fault that was possible in firmware 3.2.3.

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

// The board as wired: relay UP of shutter 1 is low-level triggered, the others high.
struct Board {
  AppConfig cfg;
  ConfigStore store;
  std::unique_ptr<ShutterController> c;
  std::unique_ptr<ButtonManager> b;

  static void flashNew() {
    Preferences::failWrites() = false;
    Preferences::store().clear();
    for (int& p : gPin) p = HIGH;  // buttons released
    ConfigStore s;
    AppConfig c;
    s.load(c);
    c.shutters[0].relay.upActiveHigh = false;
    for (ShutterConfig& sh : c.shutters) sh.travelUpMs = sh.travelDownMs = 10000;
    s.confirmWiring(c);
  }
  void boot() {
    gTimers.clear();
    store.load(cfg);
    c.reset(new ShutterController);
    b.reset(new ButtonManager);
    c->begin(cfg, store);
    b->begin(cfg, *c);
    run(600);  // the reverse delay after a start
  }
  Board() { boot(); }

  bool up(int i) const { return (gPin[cfg.shutters[i].relay.upPin] == HIGH) == (i != 0); }
  bool down(int i) const { return gPin[cfg.shutters[i].relay.downPin] == HIGH; }
  bool off(int i) const { return !up(i) && !down(i); }
  void press(int pin, bool on = true) { gPin[pin] = on ? LOW : HIGH; }
  void pass() {
    b->loop(gNowMs);
    c->loop(gNowMs);
    CHECK(!(up(0) && down(0)) && !(up(1) && down(1)));
  }
  void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      gNowMs += 10;
      for (auto& tm : gTimers)
        if (tm->running && gNowMs * 1000ULL >= tm->atUs) { tm->running = false; tm->callback(tm->arg); }
      pass();
    }
  }
  bool cmd(int i, ShutterAction a, float p = 0, CommandSource s = CommandSource::Cloud) {
    return c->command(static_cast<uint8_t>(i), a, p, s);
  }
  void rf(int i, int16_t code) {
    const RemoteCodes& r = cfg.shutters[i].rf;
    rfRaw(r.remoteId, r.channel, code);
  }
  void rfRaw(uint32_t id, uint16_t ch, int16_t code);
  float pos(int i) const { return c->shutter(static_cast<uint8_t>(i)).position(); }
  bool known(int i) const { return c->shutter(static_cast<uint8_t>(i)).positionKnown(); }
  bool idle(int i) const { return c->shutter(static_cast<uint8_t>(i)).idle(); }
};

void Board::rfRaw(uint32_t id, uint16_t ch, int16_t code) {
  c->onRfCode(RfEvent{aok::build(0xA3, id, ch, static_cast<uint8_t>(code)), 3, false, gNowMs});
}

static constexpr auto Open = ShutterAction::Open;
static constexpr auto Close = ShutterAction::Close;
static constexpr auto Stop = ShutterAction::Stop;
static constexpr auto Pos = ShutterAction::SetPosition;

static void setKnown(Board& x, float p0, float p1 = 0) {
  x.c->calibrate(0, p0);
  x.c->calibrate(1, p1);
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
  AppConfig cfg;
  ConfigStore store;
  store.load(cfg);
  ShutterController c;
  c.begin(cfg, store);
  gLog = "";
  CHECK(!c.command(0, Open, 0, CommandSource::App));
  CHECK(logged("1: ignored open, the wiring is not confirmed") == 1);
  for (int i = 0; i < 10; ++i) { gNowMs += 500; c.loop(gNowMs); }
  for (const ShutterConfig& s : cfg.shutters) CHECK(gPin[s.relay.upPin] == 7 && gPin[s.relay.downPin] == 7);

  // Another reason has its own message: a relay pin that is not set.
  Board::flashNew();
  store.load(cfg);
  cfg.shutters[0].relay.downPin = kNoPin;
  ShutterController noPin;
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
  x.c->halt("test");
  x.c->erasePositions();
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
  x.c->loop(stale);
  CHECK(x.off(0));
  const float at = x.pos(0);
  const uint32_t offAt = gNowMs;
  while (x.off(0) && gNowMs - offAt < 3000) {
    x.run(10);
    if (x.off(0)) CHECK(near(x.pos(0), x.c->shutter(0).position(), 0.01f) && x.pos(0) >= at);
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
  y.c->halt("update");
  CHECK(y.off(0) && !y.cmd(0, Close) && y.cmd(0, Stop));
  y.run(1000);
  CHECK(y.off(0));
  y.boot();
  CHECK(y.known(0) && near(y.pos(0), 40));
  y.c->halt("update failed");
  y.c->release();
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
  CHECK(strcmp(x.c->shutter(0).stateName(), "stopped") == 0);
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
  x.c->halt("restart");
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
  x.c->calibrate(0, NAN);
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
  printf("A STOP button sends one stop, also as part of both STOP buttons\n");
  Board::flashNew();
  Board x;
  setKnown(x, 50, 50);
  const ShutterButtons& k0 = x.cfg.shutters[0].buttons;
  const ShutterButtons& k1 = x.cfg.shutters[1].buttons;
  x.cmd(0, Open);
  x.cmd(1, Close);
  x.run(1000);
  gLog = "";
  uint32_t n = x.c->stopCount(0);
  x.press(k0.stop);
  x.run(300);
  CHECK(x.off(0) && x.down(1));
  CHECK(logged("1: stop (button)") == 1 && logged("2: stop") == 0 && x.c->stopCount(0) == n + 1);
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
    CHECK(logged("1: stop (button)") == 1 && logged("2: stop (button)") == 1 && logged("Both STOP buttons") == 1);
    x.press(k0.stop, false);
    x.press(k1.stop, false);
    x.run(700);
  }

  // UP and DOWN hold the shutter already: a STOP press still counts.
  x.press(k0.up);
  x.press(k0.down);
  x.run(100);
  n = x.c->stopCount(0);
  x.press(k0.stop);
  x.run(100);
  CHECK(x.off(0) && x.c->stopCount(0) == n + 1);
}

static void testUpAndDown() {
  printf("UP and DOWN together: stop until both are released\n");
  Board::flashNew();
  Board x;
  setKnown(x, 50, 50);
  const ShutterButtons& k = x.cfg.shutters[0].buttons;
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
    const ShutterButtons& k = x.cfg.shutters[0].buttons;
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

// Any order of commands with any pauses: never both relays, and always a full
// pause between the directions. pass() checks the first, this the second.
static void testRandom() {
  printf("200000 random steps on both shutters\n");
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
    }
  };
  for (int n = 0; n < 200000; ++n) {
    if (rnd(20) == 0) {
      const uint32_t a = rnd(4);
      x.cmd(static_cast<int>(rnd(2)), a == 0 ? Open : a == 1 ? Close : a == 2 ? Stop : Pos, static_cast<float>(rnd(101)));
      observe();
    }
    if (rnd(50) == 0) {
      const ShutterButtons& k = x.cfg.shutters[rnd(2)].buttons;
      const int8_t pins[] = {k.up, k.stop, k.down};
      x.press(pins[rnd(3)], rnd(3) == 0);
    }
    const uint32_t stale = gNowMs;
    gNowMs += rnd(200) == 0 ? rnd(3000) : 1 + rnd(30);
    const uint32_t passed = rnd(2) ? stale : gNowMs;  // the loop's time stamp may be old
    x.b->loop(passed);
    observe();
    x.c->loop(passed);
    observe();
    if (gFailures > 20) return;
  }
  CHECK(moves > 20000);  // the test really moved something
}

int main() {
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
  testRandom();
  if (gFailures) {
    printf("\n%d check(s) FAILED\n", gFailures);
    return 1;
  }
  printf("\nAll board tests passed\n");
  return 0;
}
