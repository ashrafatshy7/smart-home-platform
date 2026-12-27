#include "ButtonManager.h"

#include "../config/PinRules.h"
#include "../core/Log.h"
#include "Pairing.h"

namespace sc {
namespace {
constexpr const char* kTag = "button";

// Why this pin cannot start the Wi-Fi setup, or nullptr. The pin of a relay must never
// become an input, and holding UP or DOWN would move the shutter. Only both together on a
// shutter without a STOP button do not. `other`: the second pin of the line, or kNoPin.
const char* pairingProblem(const AppConfig& cfg, int8_t pin, int8_t other) {
  if (const char* p = pins::problem(pin, pins::Use::Input)) return p;
  if (pin == cfg.led.pin) return "is the status LED";
#if SC_REMOTES
  if (pin == cfg.rf.rxPin) return "is the 433 MHz receiver";
#endif
#if SC_SHUTTERS
  for (const ShutterConfig& s : cfg.shutters) {
    if (pin == s.relay.upPin || pin == s.relay.downPin) return "switches a relay";
    const Buttons& b = s.buttons;
    if (pin != b.up && pin != b.down) continue;
    if (!withoutStop(b) || other != (pin == b.up ? b.down : b.up))
      return "is an UP or DOWN button (possible only as both buttons of a shutter without STOP)";
  }
#else
  (void)other;
#endif
#if SC_LIGHTS
  for (const LightConfig& l : cfg.lights)
    if (pin == l.relayPin) return "switches a relay";
#endif
  return nullptr;
}
}  // namespace

#if SC_SHUTTERS
bool ButtonManager::begin(const AppConfig& cfg, ShutterController& controller) {
  shutters_.begin(cfg, controller, millis());
  return beginBoard(cfg);
}
#else
bool ButtonManager::begin(const AppConfig& cfg) { return beginBoard(cfg); }
#endif

void ButtonManager::setTiming(const ButtonsConfig& b) {
  debounceMs_ = b.debounceMs;
#if SC_SHUTTERS
  shutters_.setTiming(b);
#endif
}

bool ButtonManager::beginBoard(const AppConfig& cfg) {
  debounceMs_ = cfg.buttons.debounceMs;
  const uint32_t now = millis();
  resetEnabled_ = cfg.device.resetPin != kNoPin;
  if (resetEnabled_) {
    pinMode(cfg.device.resetPin, INPUT_PULLUP);
    const bool pressed = readPressed(cfg.device.resetPin);
    reset_ = ResetButton{cfg.device.resetPin, Debouncer{}, now, pressed};
    reset_.input.reset(pressed, now);
    resetHoldMs_ = cfg.device.resetHoldS * 1000UL;
  }
  return beginPairing(cfg, now);
}

bool ButtonManager::beginPairing(const AppConfig& cfg, uint32_t nowMs) {
  pairingCount_ = 0;
  const Pairing* p = Pairing::inUse();
  if (!p) {
    SC_LOGW(kTag, "No Pairing line in the sketch: no button starts the Wi-Fi setup");
    return true;
  }
  const int8_t gpio[] = {p->button(), p->second()};
  const uint8_t count = p->second() == kNoPin ? 1 : 2;
  // Both or none: with one of two left, a long STOP would already start the setup.
  for (uint8_t i = 0; i < count; ++i) {
    if (const char* why = pairingProblem(cfg, gpio[i], gpio[1 - i])) {
      SC_LOGE(kTag, "The Pairing line of the sketch is not used: GPIO %d %s", gpio[i], why);
      return false;
    }
  }
  for (uint8_t i = 0; i < count; ++i) {
    pinMode(gpio[i], INPUT_PULLUP);
    pairing_[i].pin = gpio[i];
    pairing_[i].input.reset(readPressed(gpio[i]), nowMs);
  }
  pairingCount_ = count;
  if (count == 1) SC_LOGI(kTag, "Wi-Fi setup: hold the button on GPIO %d", gpio[0]);
  else SC_LOGI(kTag, "Wi-Fi setup: hold the buttons on GPIO %d and %d together", gpio[0], gpio[1]);
  if (Pairing::count() > 1) {
    SC_LOGE(kTag, "The sketch has %u Pairing lines, only the first one is used", Pairing::count());
    return false;
  }
  return true;
}

void ButtonManager::loop(uint32_t nowMs, bool settingUp) {
#if SC_SHUTTERS
  shutters_.loop(nowMs);
#endif

  // Wi-Fi gesture on the pairing buttons. It only reads them: a STOP press already
  // ran above, and nothing here moves a motor.
  if (pairingCount_ > 0) {
    for (uint8_t i = 0; i < pairingCount_; ++i)
      pairing_[i].input.update(readPressed(pairing_[i].pin), nowMs, debounceMs_);
    const bool two = pairingCount_ > 1;
    const char* what = two ? "Pairing buttons" : "Pairing button";
    const StopGesture::Event e =
        gesture_.update(pairing_[0].input.stable(), pairing_[pairingCount_ - 1].input.stable(), nowMs, settingUp);
    switch (e) {
      case StopGesture::Event::BothPressed:
        // Not for a single button: that is also what every normal STOP looks like.
        if (two) SC_LOGI(kTag, "%s: release after 5 s = EZ mode, hold 10 s = AP mode", what);
        break;
      case StopGesture::Event::SmartConfigReady:
        SC_LOGI(kTag, "%s held 5 s: release now for EZ mode, keep holding for AP mode", what);
        break;
      case StopGesture::Event::StartSmartConfig:
      case StopGesture::Event::StartSoftAp:
      case StopGesture::Event::Cancel:
        SC_LOGW(kTag, "%s: %s", what, toString(e));
        gestureEvent_ = e;
        break;
      case StopGesture::Event::None:
        break;
    }
  }

  if (resetEnabled_) {
    if (reset_.input.update(readPressed(reset_.pin), nowMs, debounceMs_) && reset_.input.stable()) {
      reset_.pressedMs = nowMs;
      reset_.longDone = false;
      SC_LOGI(kTag, "Reset button pressed: hold %lu s for a factory reset", static_cast<unsigned long>(resetHoldMs_ / 1000));
    }
    if (reset_.input.stable() && !reset_.longDone && elapsedMs(nowMs, reset_.pressedMs) >= resetHoldMs_) {
      reset_.longDone = true;
      resetRequested_ = true;
      // The same button can be the pairing button. The reset wins; AP mode opens after it.
      gestureEvent_ = StopGesture::Event::None;
    }
  }
}

StopGesture::Event ButtonManager::takeGestureEvent() {
  const StopGesture::Event e = gestureEvent_;
  gestureEvent_ = StopGesture::Event::None;
  return e;
}

bool ButtonManager::takeFactoryResetRequest() {
  const bool r = resetRequested_;
  resetRequested_ = false;
  return r;
}

}  // namespace sc
