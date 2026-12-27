#pragma once
// The push buttons of the shutters (to GND, internal pull-up): UP / STOP / DOWN per shutter,
// debounced in software. The action runs on the press edge (no delay); holding a
// button for long_press_ms also applies it to every other shutter when enabled.
// STOP has priority: while it is held its shutter does not move, whoever asks (the
// controller blocks every source). UP and DOWN together also stop the shutter,
// until both are released. Any STOP ends a long press that is still counting.
//
// A shutter with UP and DOWN but no STOP button: a press while it moves stops it at once.
// When the button is released the shutter starts to move, unless that press stopped a
// movement in the button's own direction. Starting on the release is what keeps it still
// when both are pressed together, however late the second one comes: they can be the
// pairing buttons.

#include "../core/Types.h"
#if SC_SHUTTERS

#include <Arduino.h>

#include "../config/Config.h"
#include "../input/Debouncer.h"

namespace sc {

class ShutterController;

// UP and DOWN, but no STOP button.
inline bool withoutStop(const Buttons& b) { return b.up != kNoPin && b.down != kNoPin && b.stop == kNoPin; }

class ShutterButtons {
 public:
  void begin(const AppConfig& cfg, ShutterController& controller, uint32_t nowMs);
  void loop(uint32_t nowMs);
  bool stopHeld(uint8_t shutter) const;
  // New debounce / long-press settings, effective immediately.
  void setTiming(const ButtonsConfig& b) {
    debounceMs_ = b.debounceMs;
    longPressMs_ = b.longPressMs;
    longPressAll_ = b.longPressAll;
  }

 private:
  struct Button {
    int8_t pin;
    uint8_t shutter;
    DeviceAction action;
    Debouncer input;  // stable(): true = pressed
    uint32_t pressedMs;
    bool longDone;
    bool live;           // false: held since the start (wiring?), ignored until released
    uint32_t stopsSeen;  // the shutter's stop count when the button was pressed
    bool moveOnRelease;  // only for a shutter without a STOP button
  };

  bool directionHeld(uint8_t shutter, DeviceAction action) const;
  void pressedWithoutStop(Button& b);

  bool readPressed(int8_t pin) const { return digitalRead(pin) == LOW; }
  bool debounce(Button& b, uint32_t nowMs) { return b.input.update(readPressed(b.pin), nowMs, debounceMs_); }

  static constexpr uint8_t kMaxButtons = kMaxDevices * 3;
  Button buttons_[kMaxButtons] = {};
  uint8_t count_ = 0;
  int8_t stopIndex_[kMaxDevices] = {};  // index in buttons_, -1 = none
  bool conflict_[kMaxDevices] = {};     // UP and DOWN together: wait until both are released
  bool noStop_[kMaxDevices] = {};       // has UP and DOWN, but no STOP button
  uint16_t debounceMs_ = 0;
  uint16_t longPressMs_ = 0;
  bool longPressAll_ = false;
  ShutterController* controller_ = nullptr;
};

}  // namespace sc

#endif  // SC_SHUTTERS
