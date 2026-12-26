#include "ButtonManager.h"

#include "../core/Log.h"
#include "../shutter/ShutterController.h"

namespace sc {
namespace {
constexpr const char* kTag = "button";
}

void ButtonManager::begin(const AppConfig& cfg, ShutterController& controller) {
  controller_ = &controller;
  debounceMs_ = cfg.buttons.debounceMs;
  longPressMs_ = cfg.buttons.longPressMs;
  longPressAll_ = cfg.buttons.longPressAll;
  count_ = 0;
  for (int8_t& s : stopIndex_) s = -1;

  const uint32_t now = millis();
  auto add = [&](int8_t pin, uint8_t shutter, ShutterAction action) {
    if (pin == kNoPin || count_ >= kMaxButtons) return;
    pinMode(pin, INPUT_PULLUP);
    const bool pressed = readPressed(pin);
    // A button that is already held at boot only acts after it has been released.
    Button& b = buttons_[count_];
    b = Button{pin, shutter, action, Debouncer{}, now, true, !pressed, 0};
    b.input.reset(pressed, now);
    if (action == ShutterAction::Stop) stopIndex_[shutter] = static_cast<int8_t>(count_);
    ++count_;
    if (pressed) SC_LOGW(kTag, "GPIO %d reads pressed at startup (wiring?)", pin);
  };
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const ShutterButtons& b = cfg.shutters[i].buttons;
    add(b.up, i, ShutterAction::Open);
    add(b.stop, i, ShutterAction::Stop);
    add(b.down, i, ShutterAction::Close);
    controller.setHeld(i, stopHeld(i));
  }

  resetEnabled_ = cfg.device.resetPin != kNoPin;
  if (resetEnabled_) {
    pinMode(cfg.device.resetPin, INPUT_PULLUP);
    const bool pressed = readPressed(cfg.device.resetPin);
    reset_ = Button{cfg.device.resetPin, 0, ShutterAction::Stop, Debouncer{}, now, pressed, !pressed, 0};
    reset_.input.reset(pressed, now);
    resetHoldMs_ = cfg.device.resetHoldS * 1000UL;
  }
  SC_LOGI(kTag, "%u buttons, debounce %u ms, long press for all shutters %s", count_, debounceMs_,
          longPressAll_ ? "on" : "off");
}

bool ButtonManager::stopHeld(uint8_t shutter) const {
  return shutter < kShutterCount && stopIndex_[shutter] >= 0 && buttons_[stopIndex_[shutter]].input.stable();
}

bool ButtonManager::directionHeld(uint8_t shutter, ShutterAction action) const {
  for (uint8_t i = 0; i < count_; ++i) {
    const Button& b = buttons_[i];
    if (b.shutter == shutter && b.action == action && b.live && b.input.stable()) return true;
  }
  return false;
}

void ButtonManager::loop(uint32_t nowMs) {
  bool changed[kMaxButtons] = {};
  for (uint8_t i = 0; i < count_; ++i) {
    changed[i] = debounce(buttons_[i], nowMs);
    if (!buttons_[i].input.stable()) buttons_[i].live = true;
  }
  bool stopped[kShutterCount] = {};  // setHeld() sent the STOP in this pass
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const bool up = directionHeld(i, ShutterAction::Open);
    const bool down = directionHeld(i, ShutterAction::Close);
    if (up && down && !conflict_[i]) SC_LOGI(kTag, "UP and DOWN of shutter %u together: stopped", i + 1);
    conflict_[i] = (up && down) || (conflict_[i] && (up || down));
    stopped[i] = controller_->setHeld(i, stopHeld(i) || conflict_[i]);
  }

  // STOP presses first, so a STOP pressed in the same pass as UP / DOWN wins.
  for (int pass = 0; pass < 2; ++pass) {
    for (uint8_t i = 0; i < count_; ++i) {
      Button& b = buttons_[i];
      if ((b.action == ShutterAction::Stop) != (pass == 0)) continue;
      if (changed[i]) {
        if (!b.input.stable()) continue;
        b.pressedMs = nowMs;
        b.longDone = false;
        b.stopsSeen = controller_->stopCount(b.shutter);
        if (b.action != ShutterAction::Stop && (stopHeld(b.shutter) || conflict_[b.shutter])) {
          b.longDone = true;
          SC_LOGI(kTag, "%s ignored: %s of shutter %u held", toString(b.action),
                  stopHeld(b.shutter) ? "STOP" : "UP and DOWN", b.shutter + 1);
          continue;
        }
        if (b.action == ShutterAction::Stop && stopped[b.shutter]) continue;  // not a second time
        controller_->command(b.shutter, b.action, 0, CommandSource::Button);
      } else if (b.input.stable() && longPressAll_ && !b.longDone && elapsedMs(nowMs, b.pressedMs) >= longPressMs_) {
        b.longDone = true;
        // Stopped since the press (button, app, remote...): it must not move the others.
        if (b.action != ShutterAction::Stop && controller_->stopCount(b.shutter) != b.stopsSeen) continue;
        SC_LOGI(kTag, "Long press: %s all shutters", toString(b.action));
        controller_->command(kAllShutters, b.action, 0, CommandSource::Button, b.shutter);
      }
    }
  }

  // Wi-Fi gesture on the two STOP buttons. It only reads them: the STOP presses
  // above already ran, and nothing here moves a motor.
  if (kShutterCount >= 2 && stopIndex_[0] >= 0 && stopIndex_[1] >= 0) {
    const StopGesture::Event e = gesture_.update(stopHeld(0), stopHeld(1), nowMs);
    switch (e) {
      case StopGesture::Event::BothPressed:
        // Each STOP stopped its own shutter when it was pressed, and still holds it.
        SC_LOGI(kTag, "Both STOP buttons: all shutters stopped (release after 5 s = EZ mode, hold 10 s = AP mode)");
        break;
      case StopGesture::Event::SmartConfigReady:
        SC_LOGI(kTag, "Both STOP buttons held 5 s: release now for EZ mode, keep holding for AP mode");
        break;
      case StopGesture::Event::StartSmartConfig:
      case StopGesture::Event::StartSoftAp:
        SC_LOGW(kTag, "STOP gesture: %s", toString(e));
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
