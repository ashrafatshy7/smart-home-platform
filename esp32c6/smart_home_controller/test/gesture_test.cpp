// Host test: the STOP-button Wi-Fi gesture and the button debouncer.
// Simulates the main loop at 1 ms steps with raw (bouncing) button levels.

#include <stdio.h>

#include <vector>

#include "../src/input/Debouncer.h"
#include "../src/input/StopGesture.h"

using namespace sc;
using Ev = StopGesture::Event;

static int gFailures = 0;
#define CHECK(cond)                                            \
  do {                                                         \
    if (!(cond)) {                                             \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                             \
    }                                                          \
  } while (0)

// Two raw STOP inputs -> debouncers -> gesture, like ButtonManager.
struct Rig {
  static constexpr uint16_t kDebounce = 30;
  Debouncer a, b;
  StopGesture g;
  uint32_t now;
  std::vector<std::pair<uint32_t, Ev>> events;
  bool readySeen = false;
  bool settingUp = false;  // EZ or AP mode is on; Cancel ends it, like the app does

  explicit Rig(uint32_t start = 1000) : now(start) {
    a.reset(false, now);
    b.reset(false, now);
  }
  // Runs `ms` milliseconds with the given raw levels.
  void run(uint32_t ms, bool rawA, bool rawB) {
    for (uint32_t i = 0; i < ms; ++i) {
      ++now;
      a.update(rawA, now, kDebounce);
      b.update(rawB, now, kDebounce);
      const Ev e = g.update(a.stable(), b.stable(), now, settingUp);
      if (e != Ev::None) events.push_back({now, e});
      if (e == Ev::Cancel) settingUp = false;
      if (e == Ev::StartSmartConfig || e == Ev::StartSoftAp) settingUp = true;
      readySeen |= g.readyShown();
    }
  }
  int count(Ev e) const {
    int n = 0;
    for (auto& x : events) n += x.second == e;
    return n;
  }
  bool started(Ev e) const { return count(e) > 0; }
};

// Hold both for `holdMs`, then release both. Debouncing delays the press and
// the release equally, so the gesture measures exactly holdMs.
static Rig hold(uint32_t holdMs, uint32_t start = 1000, bool settingUp = false) {
  Rig r(start);
  r.settingUp = settingUp;
  r.run(100, false, false);
  r.run(holdMs, true, true);
  r.run(200, false, false);
  return r;
}

static uint32_t at(const Rig& r, Ev e) {
  for (auto& x : r.events)
    if (x.second == e) return x.first;
  return 0;
}

static void testHoldTimes() {
  printf("Hold durations\n");
  {
    Rig r = hold(3000);
    CHECK(r.count(Ev::BothPressed) == 1);
    CHECK(!r.started(Ev::SmartConfigReady) && !r.started(Ev::StartSmartConfig) && !r.started(Ev::StartSoftAp));
  }
  {
    Rig r = hold(4990);  // just under 5 s: normal STOP only
    CHECK(!r.started(Ev::StartSmartConfig) && !r.started(Ev::SmartConfigReady));
  }
  {
    Rig r = hold(5000);  // released at exactly 5 s: EZ mode
    CHECK(r.count(Ev::StartSmartConfig) == 1);
    CHECK(!r.started(Ev::StartSoftAp));
    CHECK(at(r, Ev::StartSmartConfig) - at(r, Ev::BothPressed) == 5000);
  }
  {
    Rig r = hold(5001);  // the ready feedback shows at exactly 5 s, before the release
    CHECK(r.count(Ev::SmartConfigReady) == 1 && r.count(Ev::StartSmartConfig) == 1);
    CHECK(at(r, Ev::SmartConfigReady) - at(r, Ev::BothPressed) == 5000);
  }
  {
    Rig r = hold(7000);
    CHECK(r.readySeen);
    CHECK(r.count(Ev::StartSmartConfig) == 1 && !r.started(Ev::StartSoftAp));
    // The ready feedback comes at 5 s, EZ mode only on release.
    CHECK(at(r, Ev::SmartConfigReady) - at(r, Ev::BothPressed) == 5000);
    CHECK(at(r, Ev::StartSmartConfig) - at(r, Ev::BothPressed) == 7000);
  }
  {
    Rig r = hold(9900);
    CHECK(r.count(Ev::StartSmartConfig) == 1 && !r.started(Ev::StartSoftAp));
  }
  {
    Rig r = hold(10000);  // exactly 10 s: AP mode, never EZ mode
    CHECK(r.count(Ev::StartSoftAp) == 1);
    CHECK(!r.started(Ev::StartSmartConfig));
    CHECK(at(r, Ev::StartSoftAp) - at(r, Ev::BothPressed) == 10000);
  }
  {
    Rig r = hold(15000);  // AP mode once, not repeated while held, nothing on release
    CHECK(r.count(Ev::StartSoftAp) == 1);
    CHECK(!r.started(Ev::StartSmartConfig));
    CHECK(at(r, Ev::StartSoftAp) - at(r, Ev::BothPressed) == 10000);  // started while still held
  }
}

static void testSingleAndStaggered() {
  printf("One button, staggered presses, partial release\n");
  {
    Rig r;
    r.run(100, false, false);
    r.run(20000, true, false);  // one STOP held 20 s: never provisioning
    r.run(200, false, false);
    CHECK(r.events.empty());
  }
  {
    Rig r;  // timing starts when the second button goes down
    r.run(100, false, false);
    r.run(3000, true, false);
    r.run(Rig::kDebounce + 4000, true, true);  // both for 4 s (7 s for A)
    r.run(200, false, false);
    CHECK(r.count(Ev::BothPressed) == 1);
    CHECK(!r.started(Ev::StartSmartConfig) && !r.started(Ev::SmartConfigReady));
  }
  {
    Rig r;
    r.run(100, false, false);
    r.run(Rig::kDebounce + 6000, true, true);
    r.run(Rig::kDebounce + 10, false, true);  // releasing either button after 5 s starts EZ mode
    CHECK(r.count(Ev::StartSmartConfig) == 1);
    r.run(10000, false, true);  // B still held: nothing more
    r.run(Rig::kDebounce + 10, true, true);  // pressed again before both were released: ignored
    r.run(12000, true, true);
    CHECK(r.count(Ev::StartSmartConfig) == 1 && !r.started(Ev::StartSoftAp));
    CHECK(r.count(Ev::BothPressed) == 1);
    r.run(200, false, false);  // both released: a new gesture is accepted
    r.run(Rig::kDebounce + 10010, true, true);
    CHECK(r.count(Ev::StartSoftAp) == 1);
  }
  {
    Rig r;  // released early with one button still down: must release both first
    r.run(100, false, false);
    r.run(Rig::kDebounce + 2000, true, true);
    r.run(Rig::kDebounce + 10, true, false);
    r.run(Rig::kDebounce + 10, true, true);  // B back down while A never released
    r.run(11000, true, true);
    CHECK(!r.started(Ev::StartSoftAp) && !r.started(Ev::StartSmartConfig));
    CHECK(r.count(Ev::BothPressed) == 1);
  }
  {
    Rig r;  // held at boot: ignored until released
    r.a.reset(true, r.now);
    r.b.reset(true, r.now);
    r.run(12000, true, true);
    CHECK(r.events.empty());
    r.run(200, false, false);
    r.run(Rig::kDebounce + 5500, true, true);
    r.run(200, false, false);
    CHECK(r.count(Ev::StartSmartConfig) == 1);
  }
}

static void testBounce() {
  printf("Contact bounce\n");
  {
    Rig r;
    r.run(100, false, false);
    // Bouncy press: 12 short toggles of 3 ms, then a clean hold of 6 s.
    for (int i = 0; i < 12; ++i) r.run(3, i % 2 == 0, i % 2 == 0);
    r.run(Rig::kDebounce + 6000, true, true);
    // Bouncy release.
    for (int i = 0; i < 12; ++i) r.run(3, i % 2 == 1, i % 2 == 1);
    r.run(200, false, false);
    CHECK(r.count(Ev::BothPressed) == 1);
    CHECK(r.count(Ev::StartSmartConfig) == 1);
  }
  {
    Rig r;  // a 20 ms glitch while held does not release the buttons
    r.run(100, false, false);
    r.run(Rig::kDebounce + 4000, true, true);
    r.run(20, false, true);
    r.run(6500, true, true);
    CHECK(r.count(Ev::StartSoftAp) == 1);
    CHECK(!r.started(Ev::StartSmartConfig));
  }
  {
    Debouncer d;
    d.reset(false, 0);
    CHECK(!d.update(true, 1, 30));
    CHECK(!d.update(true, 30, 30));
    CHECK(d.update(true, 31, 30) && d.stable());
    CHECK(!d.update(true, 40, 30));
  }
}

static void testCancel() {
  printf("2 s end a running Wi-Fi setup\n");
  for (uint32_t ms : {100u, 1000u, 1990u}) CHECK(!hold(ms, 1000, true).started(Ev::Cancel));
  for (uint32_t ms : {2000u, 2001u, 3000u, 4990u}) {
    Rig r = hold(ms, 1000, true);  // at 2 s, while still held, once
    CHECK(r.count(Ev::Cancel) == 1 && at(r, Ev::Cancel) - at(r, Ev::BothPressed) == 2000);
    CHECK(!r.started(Ev::StartSmartConfig) && !r.started(Ev::StartSoftAp) && !r.readySeen);
    CHECK(!hold(ms).started(Ev::Cancel));  // no setup is running: nothing to end
  }
  {  // Holding on still starts EZ / AP mode: a new device is in AP mode by itself.
    Rig r = hold(5500, 1000, true);
    CHECK(r.count(Ev::Cancel) == 1 && r.count(Ev::SmartConfigReady) == 1 && r.count(Ev::StartSmartConfig) == 1);
    Rig ap = hold(12000, 1000, true);  // and the AP mode it starts at 10 s is not ended by the same hold
    CHECK(ap.count(Ev::Cancel) == 1 && ap.count(Ev::StartSoftAp) == 1 && ap.settingUp);
  }
  {  // Started by a hold, ended by the next one.
    Rig r = hold(5500);
    CHECK(r.settingUp && !r.started(Ev::Cancel));
    r.run(1000, true, false);  // one of two buttons does not count
    r.run(3000, true, false);
    CHECK(r.settingUp);
    r.run(200, false, false);
    r.run(2500, true, true);
    r.run(200, false, false);
    CHECK(!r.settingUp && r.count(Ev::Cancel) == 1 && r.count(Ev::StartSmartConfig) == 1);
  }
  {  // The setup begins later in the same hold (from the app): that hold does not end it.
    Rig r;
    r.run(100, false, false);
    r.run(Rig::kDebounce + 3000, true, true);
    r.settingUp = true;
    r.run(1000, true, true);
    r.run(200, false, false);
    CHECK(r.settingUp && !r.started(Ev::Cancel));
  }
  {  // The main loop was blocked: the release is the first thing it sees after 2 s.
    StopGesture g;
    g.update(false, false, 0, true);
    g.update(true, true, 10, true);
    CHECK(g.update(false, false, 3000, true) == Ev::Cancel);
    CHECK(g.update(false, false, 6000, true) == Ev::None);
    g.update(true, true, 7000, true);
    CHECK(g.update(false, false, 12500, true) == Ev::StartSmartConfig);
    CHECK(g.update(false, false, 12510, true) == Ev::None);
  }
  Rig r = hold(3000, 0xFFFFFFFFu - 1000, true);  // across the millis() overflow
  CHECK(at(r, Ev::Cancel) - at(r, Ev::BothPressed) == 2000);
}

static void testWrap() {
  printf("millis() overflow\n");
  {
    Rig r = hold(7000, 0xFFFFFFFFu - 3000);  // the gesture spans the 32-bit wrap
    CHECK(r.count(Ev::SmartConfigReady) == 1 && r.count(Ev::StartSmartConfig) == 1);
    CHECK(!r.started(Ev::StartSoftAp));
  }
  {
    Rig r = hold(10500, 0xFFFFFFFFu - 6000);
    CHECK(r.count(Ev::StartSoftAp) == 1 && !r.started(Ev::StartSmartConfig));
  }
  {
    Rig r = hold(3000, 0xFFFFFFFFu - 1000);
    CHECK(!r.started(Ev::StartSmartConfig) && !r.started(Ev::StartSoftAp));
  }
}

int main() {
  testHoldTimes();
  testSingleAndStaggered();
  testBounce();
  testCancel();
  testWrap();
  if (gFailures) {
    printf("%d check(s) failed\n", gFailures);
    return 1;
  }
  printf("All gesture tests passed\n");
  return 0;
}
