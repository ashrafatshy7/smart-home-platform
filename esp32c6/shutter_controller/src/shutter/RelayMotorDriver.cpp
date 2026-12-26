#include "RelayMotorDriver.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_system.h>

#include "../core/Log.h"

namespace sc {
namespace {
constexpr const char* kTag = "relay";
constexpr uint32_t kMinDeadTimeMs = 300;    // whatever the settings say
constexpr uint32_t kMaxLateStartMs = 2000;  // a start that waited longer than this is dropped
constexpr uint32_t kTimerExtraMs = 500;     // the main loop is first, the timer is the backup

RelayMotorDriver* gDrivers[kShutterCount] = {};

void allOff() {
  for (RelayMotorDriver* d : gDrivers)
    if (d) d->cut();
}
}  // namespace

RelayMotorDriver::~RelayMotorDriver() {
  for (RelayMotorDriver*& d : gDrivers)
    if (d == this) d = nullptr;
}

void RelayMotorDriver::configure(const RelayConfig& cfg, uint32_t maxOnMs, const char* name) {
  cfg_ = cfg;
  maxOnMs_ = maxOnMs;
  name_ = name;
}

uint32_t RelayMotorDriver::deadTimeMs() const { return cfg_.deadTimeMs > kMinDeadTimeMs ? cfg_.deadTimeMs : kMinDeadTimeMs; }

// gpio_set_level, not digitalWrite: the Arduino core ignores digitalWrite until
// pinMode was called, and the "off" level must be there before the pin drives.
void RelayMotorDriver::write(int8_t pin, bool activeHigh, bool on) {
  if (pin == kNoPin) return;
  gpio_set_level(static_cast<gpio_num_t>(pin), (on == activeHigh) ? 1 : 0);
}

bool RelayMotorDriver::begin() {
  if (cfg_.upPin == kNoPin || cfg_.downPin == kNoPin) {
    SC_LOGE(kTag, "%s: relay pins are not configured", name_);
    return false;
  }
  // Set the "off" level before switching the pins to outputs, so the relays do not click at boot.
  writeUp(false);
  writeDown(false);
  pinMode(cfg_.upPin, OUTPUT);
  pinMode(cfg_.downPin, OUTPUT);
  writeUp(false);
  writeDown(false);
  active_ = wanted_ = Direction::None;
  pending_ = false;
  // Before this start a relay may have been on until a moment ago.
  resting_ = true;
  offSinceMs_ = millis();
  effectiveAt_ = millis() | 1u;

  bool registered = false;
  for (RelayMotorDriver*& d : gDrivers) {
    if (d == this) registered = true;
    if (registered || d) continue;
    d = this;
    registered = true;
  }
  static bool handler = false;
  if (!handler) {
    handler = esp_register_shutdown_handler(allOff) == ESP_OK;
    if (!handler) SC_LOGE(kTag, "No shutdown handler: the relays are not switched off before every restart");
  }
  if (!timer_) {
    esp_timer_create_args_t a = {};
    a.callback = &RelayMotorDriver::onTimer;
    a.arg = this;
    a.name = "relay_off";
    if (esp_timer_create(&a, &timer_) != ESP_OK) {
      timer_ = nullptr;
      SC_LOGE(kTag, "%s: no safety timer; only the main loop limits the relay time", name_);
    }
  }
  SC_LOGI(kTag, "%s: UP relay GPIO %d (on %s), DOWN relay GPIO %d (on %s), dead time %lu ms", name_, cfg_.upPin,
          cfg_.upActiveHigh ? "HIGH" : "LOW", cfg_.downPin, cfg_.downActiveHigh ? "HIGH" : "LOW",
          static_cast<unsigned long>(deadTimeMs()));
  return true;
}

void RelayMotorDriver::cut() {
  writeUp(false);
  writeDown(false);
}

// In the timer's task, which runs before the main loop (higher priority, one core).
void RelayMotorDriver::onTimer(void* self) {
  auto* d = static_cast<RelayMotorDriver*>(self);
  d->cut();
  d->cut_.store(true);
}

void RelayMotorDriver::drive(Direction d) {
  // Break before make: both off first, then at most one on.
  writeUp(false);
  writeDown(false);
  const uint32_t now = millis();
  if (active_ != Direction::None && d != active_) {
    resting_ = true;
    offSinceMs_ = now;
  }
  if (timer_) esp_timer_stop(timer_);  // not running: nothing to stop
  cut_.store(false);                   // an earlier cut is about an earlier movement
  if (d != Direction::None && d != active_) {
    onSinceMs_ = now;
    if (timer_ && maxOnMs_) esp_timer_start_once(timer_, (static_cast<uint64_t>(maxOnMs_) + kTimerExtraMs) * 1000ULL);
  }
  active_ = d;
  if (d == Direction::Up) writeUp(true);
  if (d == Direction::Down) writeDown(true);
  effectiveAt_ = now | 1u;
}

void RelayMotorDriver::command(MotorCommand cmd, uint32_t) {
  wanted_ = directionOf(cmd);
  pending_ = false;
  if (wanted_ == Direction::None) {
    drive(Direction::None);
    return;
  }
  if (wanted_ == active_) {  // already running that way
    effectiveAt_ = millis() | 1u;
    return;
  }
  if (active_ != Direction::None) drive(Direction::None);  // reversing: off first
  pending_ = true;
  pendingSinceMs_ = millis();
  effectiveAt_ = 0;
  loop(pendingSinceMs_);
}

void RelayMotorDriver::loop(uint32_t) {
  const uint32_t now = millis();
  if (cut_.exchange(false) && active_ != Direction::None) {
    SC_LOGE(kTag, "%s: switched off by the safety timer (the main loop was blocked)", name_);
    drive(Direction::None);
  }
  // Ends by itself, also when nothing moves for weeks.
  if (resting_ && elapsedMs(now, offSinceMs_) >= deadTimeMs()) resting_ = false;
  if (pending_ && elapsedMs(now, pendingSinceMs_) > deadTimeMs() + kMaxLateStartMs) {
    SC_LOGW(kTag, "%s: a movement waited too long and was dropped", name_);
    pending_ = false;
    effectiveAt_ = now | 1u;
  }
  if (pending_ && !resting_) {
    pending_ = false;
    drive(wanted_);
  }
  if (active_ != Direction::None && maxOnMs_ && elapsedMs(now, onSinceMs_) >= maxOnMs_) {
    SC_LOGW(kTag, "%s: relay on for %lu ms, switching off (safety limit)", name_, static_cast<unsigned long>(maxOnMs_));
    drive(Direction::None);
  }
}

}  // namespace sc
