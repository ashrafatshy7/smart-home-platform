#include "ShutterButtons.h"
#if SC_SHUTTERS

#include "../core/Log.h"
#include "ShutterController.h"

namespace sc {
namespace {
constexpr const char* kTag = "button";
}

void ShutterButtons::begin(const AppConfig& cfg, ShutterController& controller, uint32_t now) {
  controller_ = &controller;
  setTiming(cfg.buttons);
  count_ = 0;
  for (int8_t& s : stopIndex_) s = -1;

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
  SC_LOGI(kTag, "%u buttons, debounce %u ms, long press for all shutters %s", count_, debounceMs_,
          longPressAll_ ? "on" : "off");
}

bool ShutterButtons::stopHeld(uint8_t shutter) const {
  return shutter < kMaxDevices && stopIndex_[shutter] >= 0 && buttons_[stopIndex_[shutter]].input.stable();
}

bool ShutterButtons::directionHeld(uint8_t shutter, DeviceAction action) const {
  for (uint8_t i = 0; i < count_; ++i) {
    const Button& b = buttons_[i];
    if (b.shutter == shutter && b.action == action && b.live && b.input.stable()) return true;
  }
  return false;
}

void ShutterButtons::pressedWithoutStop(Button& b) {
  const Shutter* s = Shutter::at(b.shutter);
  const ShutterModel::Motion motion = s->model().motion();
  b.moveOnRelease =
      motion != (b.action == DeviceAction::Open ? ShutterModel::Motion::Opening : ShutterModel::Motion::Closing);
  b.longDone = !b.moveOnRelease;  // it only stops this shutter: nothing for the others
  if (motion != ShutterModel::Motion::Idle)
    controller_->command(b.shutter, DeviceAction::Stop, 0, CommandSource::Button);
  b.stopsSeen = s->stopCount();
}

void ShutterButtons::loop(uint32_t nowMs) {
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
}

}  // namespace sc

#endif  // SC_SHUTTERS
