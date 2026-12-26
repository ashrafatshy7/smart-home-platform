#pragma once
// Two relays per motor: one for UP, one for DOWN. Each relay has its own on-level,
// so high- and low-level trigger modules can be mixed.
//  * Interlock: the two relays are never on together (break before make).
//  * Dead time: when reversing, both stay off for dead_time_ms first.
//    It is measured from the moment the relay really went off (millis() at the
//    pin), not from the time the main loop started its pass.
//  * Watchdog: a relay is never left on longer than maxOnMs. The main loop checks
//    it, and a one-shot timer of its own switches the pins off when the loop hangs.
//  * Restart: a software reset does not reset the pins, so a shutdown handler
//    switches every relay off first.

#include <esp_timer.h>

#include <atomic>

#include "../config/Config.h"
#include "MotorDriver.h"

namespace sc {

class RelayMotorDriver : public MotorDriver {
 public:
  ~RelayMotorDriver() override;
  void configure(const RelayConfig& cfg, uint32_t maxOnMs, const char* name);
  // New reverse delay and safety limit, effective immediately.
  void setTiming(uint16_t deadTimeMs, uint32_t maxOnMs) {
    cfg_.deadTimeMs = deadTimeMs;
    maxOnMs_ = maxOnMs;
  }
  bool begin() override;
  // Both relays off at once, from any task: no logging, no state (loop() follows up).
  void cut();
  void command(MotorCommand cmd, uint32_t nowMs) override;
  void loop(uint32_t nowMs) override;
  uint32_t effectiveAtMs() const override { return effectiveAt_; }
  Direction activeDirection() const override { return active_; }

 private:
  static void onTimer(void* self);
  void drive(Direction d);
  uint32_t deadTimeMs() const;
  void write(int8_t pin, bool activeHigh, bool on);
  void writeUp(bool on) { write(cfg_.upPin, cfg_.upActiveHigh, on); }
  void writeDown(bool on) { write(cfg_.downPin, cfg_.downActiveHigh, on); }

  RelayConfig cfg_{};
  uint32_t maxOnMs_ = 0;
  const char* name_ = "";
  Direction active_ = Direction::None;
  Direction wanted_ = Direction::None;
  bool pending_ = false;
  uint32_t pendingSinceMs_ = 0;
  bool resting_ = false;  // the dead time after switching off is still running
  uint32_t offSinceMs_ = 0;
  uint32_t onSinceMs_ = 0;
  uint32_t effectiveAt_ = 0;
  esp_timer_handle_t timer_ = nullptr;
  std::atomic<bool> cut_{false};
};

}  // namespace sc
