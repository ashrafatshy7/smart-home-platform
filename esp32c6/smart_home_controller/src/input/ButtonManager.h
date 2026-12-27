#pragma once
// The buttons of the board: the pairing buttons and the factory-reset button, and with them
// the push buttons of the shutters (../shutter/ShutterButtons.h).
//
// The pairing buttons of the sketch (Pairing.h: one, or two held together) are the Wi-Fi
// gesture (StopGesture.h): release after 5 s = EZ mode, keep holding to 10 s = AP mode,
// 2 s end a setup that is running.
// The gesture never moves a motor. The button of a light is read by the light itself
// (Light.h); it can be a pairing button too, and then switches the light when it is pressed.

#include <Arduino.h>

#include "../config/Config.h"
#include "../shutter/ShutterButtons.h"
#include "Debouncer.h"
#include "StopGesture.h"

namespace sc {

class ButtonManager {
 public:
  // False when the Pairing line of the sketch cannot be used. Everything else works then.
#if SC_SHUTTERS
  bool begin(const AppConfig& cfg, ShutterController& controller);
#else
  bool begin(const AppConfig& cfg);
#endif
  // settingUp: EZ or AP mode is on, the gesture can end it.
  void loop(uint32_t nowMs, bool settingUp = false);
  // True once when the reset button has been held for reset_hold_s.
  bool takeFactoryResetRequest();
  // The latest Wi-Fi gesture result (StartSmartConfig / StartSoftAp / Cancel), once.
  StopGesture::Event takeGestureEvent();
  // The gesture was held for 5 s and not yet released (LED feedback).
  bool gestureReady() const { return gesture_.readyShown(); }
  // New debounce / long-press settings, effective immediately.
  void setTiming(const ButtonsConfig& b);

 private:
  struct ResetButton {
    int8_t pin;
    Debouncer input;  // stable(): true = pressed
    uint32_t pressedMs;
    bool longDone;
  };

  bool beginBoard(const AppConfig& cfg);
  bool beginPairing(const AppConfig& cfg, uint32_t nowMs);
  bool readPressed(int8_t pin) const { return digitalRead(pin) == LOW; }

#if SC_SHUTTERS
  ShutterButtons shutters_;
#endif
  // Read on their own, also when they are STOP buttons of a shutter as well.
  struct PairingButton {
    int8_t pin;
    Debouncer input;
  } pairing_[2] = {};
  uint8_t pairingCount_ = 0;  // 0: no button starts the Wi-Fi setup
  StopGesture gesture_;
  StopGesture::Event gestureEvent_ = StopGesture::Event::None;
  ResetButton reset_{};
  bool resetEnabled_ = false;
  bool resetRequested_ = false;
  uint32_t resetHoldMs_ = 0;
  uint16_t debounceMs_ = 0;
};

}  // namespace sc
