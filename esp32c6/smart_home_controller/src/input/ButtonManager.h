#pragma once
// Physical push buttons (to GND, internal pull-up): UP / STOP / DOWN per shutter,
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
//
// The pairing buttons of the sketch (Pairing.h: one, or two held together) are the Wi-Fi
// gesture (StopGesture.h): release after 5 s = EZ mode, keep holding to 10 s = AP mode,
// 2 s end a setup that is running.
// The gesture never moves a motor. The button of a light is read by the light itself
// (Light.h); it can be a pairing button too, and then switches the light when it is pressed.
// Also watches the factory-reset button.

#include <Arduino.h>

#include "../config/Config.h"
#include "Debouncer.h"
#include "StopGesture.h"

namespace sc {

class ShutterController;

class ButtonManager {
 public:
  // False when the Pairing line of the sketch cannot be used. Everything else works then.
  bool begin(const AppConfig& cfg, ShutterController& controller);
  // settingUp: EZ or AP mode is on, the gesture can end it.
  void loop(uint32_t nowMs, bool settingUp = false);
  // True once when the reset button has been held for reset_hold_s.
  bool takeFactoryResetRequest();
  // The latest Wi-Fi gesture result (StartSmartConfig / StartSoftAp / Cancel), once.
  StopGesture::Event takeGestureEvent();
  // The gesture was held for 5 s and not yet released (LED feedback).
  bool gestureReady() const { return gesture_.readyShown(); }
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

  bool beginPairing(const AppConfig& cfg, uint32_t nowMs);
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
  // Read on their own, also when they are STOP buttons of a shutter as well.
  struct PairingButton {
    int8_t pin;
    Debouncer input;
  } pairing_[2] = {};
  uint8_t pairingCount_ = 0;  // 0: no button starts the Wi-Fi setup
  StopGesture gesture_;
  StopGesture::Event gestureEvent_ = StopGesture::Event::None;
  Button reset_{};
  bool resetEnabled_ = false;
  bool resetRequested_ = false;
  uint32_t resetHoldMs_ = 0;
  uint16_t debounceMs_ = 0;
  uint16_t longPressMs_ = 0;
  bool longPressAll_ = false;
  ShutterController* controller_ = nullptr;
};

}  // namespace sc
