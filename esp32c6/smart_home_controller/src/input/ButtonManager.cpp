#include "ButtonManager.h"

#include "../config/PinRules.h"
#include "../core/Log.h"
#include "../shutter/ShutterController.h"
#include "Pairing.h"

namespace sc {
namespace {
constexpr const char* kTag = "button";

bool withoutStop(const Buttons& b) { return b.up != kNoPin && b.down != kNoPin && b.stop == kNoPin; }

// Why this pin cannot start the Wi-Fi setup, or nullptr. The pin of a relay must never
// become an input, and holding UP or DOWN would move the shutter. Only both together on a
// shutter without a STOP button do not. `other`: the second pin of the line, or kNoPin.
const char* pairingProblem(const AppConfig& cfg, int8_t pin, int8_t other) {
  if (const char* p = pins::problem(pin, pins::Use::Input)) return p;
  if (pin == cfg.led.pin) return "is the status LED";
  if (pin == cfg.rf.rxPin) return "is the 433 MHz receiver";
  for (const ShutterConfig& s : cfg.shutters) {
    if (pin == s.relay.upPin || pin == s.relay.downPin) return "switches a relay";
    const Buttons& b = s.buttons;
    if (pin != b.up && pin != b.down) continue;
    if (!withoutStop(b) || other != (pin == b.up ? b.down : b.up))
      return "is an UP or DOWN button (possible only as both buttons of a shutter without STOP)";
  }
  for (const LightConfig& l : cfg.lights)
    if (pin == l.relayPin) return "switches a relay";
  return nullptr;
}
}  // namespace

bool ButtonManager::begin(const AppConfig& cfg, ShutterController& controller) {
  controller_ = &controller;
  debounceMs_ = cfg.buttons.debounceMs;
  longPressMs_ = cfg.buttons.longPressMs;
  longPressAll_ = cfg.buttons.longPressAll;
  count_ = 0;
  for (int8_t& s : stopIndex_) s = -1;

  const uint32_t now = millis();
  auto add = [&](int8_t pin, uint8_t shutter, DeviceAction action) {
    if (pin == kNoPin || count_ >= kMaxButtons) return;
    pinMode(pin, INPUT_PULLUP);
    const bool pressed = readPressed(pin);
    // A button that is already held at boot only acts after it has been released.
    Button& b = buttons_[count_];
    b = Button{pin, shutter, action, Debouncer{}, now, true, !pressed, 0, false};
    b.input.reset(pressed, now);
    if (action == DeviceAction::Stop) stopIndex_[shutter] = static_cast<int8_t>(count_);
    ++count_;
    if (pressed) SC_LOGW(kTag, "GPIO %d reads pressed at startup (wiring?)", pin);
  };
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    Shutter* s = Shutter::at(i);
    if (!s) continue;
    const Buttons& b = s->config().buttons;
    add(b.up, i, DeviceAction::Open);
    add(b.stop, i, DeviceAction::Stop);
    add(b.down, i, DeviceAction::Close);
    noStop_[i] = withoutStop(b);
    if (noStop_[i]) SC_LOGI(kTag, "Shutter %u has no STOP button: UP and DOWN also stop it", i + 1);
    s->setHeld(stopHeld(i));
  }

  resetEnabled_ = cfg.device.resetPin != kNoPin;
  if (resetEnabled_) {
    pinMode(cfg.device.resetPin, INPUT_PULLUP);
    const bool pressed = readPressed(cfg.device.resetPin);
    reset_ = Button{cfg.device.resetPin, 0, DeviceAction::Stop, Debouncer{}, now, pressed, !pressed, 0, false};
    reset_.input.reset(pressed, now);
    resetHoldMs_ = cfg.device.resetHoldS * 1000UL;
  }
  SC_LOGI(kTag, "%u buttons, debounce %u ms, long press for all shutters %s", count_, debounceMs_,
          longPressAll_ ? "on" : "off");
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

bool ButtonManager::stopHeld(uint8_t shutter) const {
  return shutter < kMaxDevices && stopIndex_[shutter] >= 0 && buttons_[stopIndex_[shutter]].input.stable();
}

bool ButtonManager::directionHeld(uint8_t shutter, DeviceAction action) const {
  for (uint8_t i = 0; i < count_; ++i) {
    const Button& b = buttons_[i];
    if (b.shutter == shutter && b.action == action && b.live && b.input.stable()) return true;
  }
  return false;
}

void ButtonManager::pressedWithoutStop(Button& b) {
  const Shutter* s = Shutter::at(b.shutter);
  const ShutterModel::Motion motion = s->model().motion();
  b.moveOnRelease =
      motion != (b.action == DeviceAction::Open ? ShutterModel::Motion::Opening : ShutterModel::Motion::Closing);
  b.longDone = !b.moveOnRelease;  // it only stops this shutter: nothing for the others
  if (motion != ShutterModel::Motion::Idle)
    controller_->command(b.shutter, DeviceAction::Stop, 0, CommandSource::Button);
  b.stopsSeen = s->stopCount();
}

void ButtonManager::loop(uint32_t nowMs, bool settingUp) {
  bool changed[kMaxButtons] = {};
  for (uint8_t i = 0; i < count_; ++i) {
    changed[i] = debounce(buttons_[i], nowMs);
    if (!buttons_[i].input.stable()) buttons_[i].live = true;
  }
  bool stopped[kMaxDevices] = {};  // setHeld() sent the STOP in this pass
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    Shutter* s = Shutter::at(i);
    if (!s) continue;
    const bool up = directionHeld(i, DeviceAction::Open);
    const bool down = directionHeld(i, DeviceAction::Close);
    if (up && down && !conflict_[i]) SC_LOGI(kTag, "UP and DOWN of shutter %u together: stopped", i + 1);
    conflict_[i] = (up && down) || (conflict_[i] && (up || down));
    stopped[i] = s->setHeld(stopHeld(i) || conflict_[i]);
  }
  for (uint8_t i = 0; i < count_; ++i) {
    Button& b = buttons_[i];
    if (conflict_[b.shutter]) {  // nothing is left of a press that became "both together"
      b.moveOnRelease = false;
      b.longDone = true;
    }
    if (!changed[i] || b.input.stable() || !b.moveOnRelease) continue;
    b.moveOnRelease = false;
    // The other button went down in the same pass: that one decides.
    if (directionHeld(b.shutter, b.action == DeviceAction::Open ? DeviceAction::Close : DeviceAction::Open)) continue;
    // Stopped since the press (app, remote...): it stays where it is.
    if (Shutter::at(b.shutter)->stopCount() == b.stopsSeen)
      controller_->command(b.shutter, b.action, 0, CommandSource::Button);
  }

  // STOP presses first, so a STOP pressed in the same pass as UP / DOWN wins.
  for (int pass = 0; pass < 2; ++pass) {
    for (uint8_t i = 0; i < count_; ++i) {
      Button& b = buttons_[i];
      if ((b.action == DeviceAction::Stop) != (pass == 0)) continue;
      if (changed[i]) {
        if (!b.input.stable()) continue;
        b.pressedMs = nowMs;
        b.longDone = false;
        b.stopsSeen = Shutter::at(b.shutter)->stopCount();
        if (b.action != DeviceAction::Stop && (stopHeld(b.shutter) || conflict_[b.shutter])) {
          b.longDone = true;
          SC_LOGI(kTag, "%s ignored: %s of shutter %u held", toString(b.action),
                  stopHeld(b.shutter) ? "STOP" : "UP and DOWN", b.shutter + 1);
          continue;
        }
        if (b.action == DeviceAction::Stop && stopped[b.shutter]) continue;  // not a second time
        if (noStop_[b.shutter]) {
          pressedWithoutStop(b);
          continue;
        }
        controller_->command(b.shutter, b.action, 0, CommandSource::Button);
      } else if (b.input.stable() && longPressAll_ && !b.longDone && elapsedMs(nowMs, b.pressedMs) >= longPressMs_) {
        b.longDone = true;
        // Stopped since the press (button, app, remote...): it must not move the others.
        if (b.action != DeviceAction::Stop && Shutter::at(b.shutter)->stopCount() != b.stopsSeen) continue;
        SC_LOGI(kTag, "Long press: %s all shutters", toString(b.action));
        controller_->command(kAllShutters, b.action, 0, CommandSource::Button, b.shutter);
      }
    }
  }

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
    if (debounce(reset_, nowMs) && reset_.input.stable()) {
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
