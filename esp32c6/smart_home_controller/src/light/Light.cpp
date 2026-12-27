#include "Light.h"

#include <driver/gpio.h>

#include "../config/ConfigStore.h"
#include "../config/Defaults.h"
#include "../core/Log.h"

namespace sc {
namespace {
constexpr const char* kTag = "light";
}

Light* Light::at(int index) {
  Device* d = find(index + 1);
  return d && d->capability() == Capability::OnOff ? static_cast<Light*>(d) : nullptr;
}

void Light::addDefaults(AppConfig& cfg) const { makeDefaultLight(cfg.lights[index()], index(), codeRelay_, codeButton_); }

// gpio_set_level, not digitalWrite: see RelayMotorDriver::write().
void Light::write(bool on) {
  gpio_set_level(static_cast<gpio_num_t>(hw_.relayPin), on == hw_.relayActiveHigh ? 1 : 0);
}

bool Light::begin(const Context& ctx) {
  cfg_ = ctx.cfg;
  hw_ = config();
  const LightConfig& c = hw_;
  if (!c.present) {  // its pins cannot be used: ConfigStore said why
    leave();
    return false;
  }
  on_ = false;
  const bool known = ctx.store->wiringKnown(index());
  relayOk_ = known && c.relayPin != kNoPin;
  if (relayOk_) {
    // The "off" level first: the relay does not click when the pin becomes an output.
    write(false);
    pinMode(c.relayPin, OUTPUT);
    write(false);
    SC_LOGI(kTag, "%u: \"%s\" relay GPIO %d (on %s)", number(), c.name, c.relayPin, c.relayActiveHigh ? "HIGH" : "LOW");
  } else if (!known) {
    SC_LOGE(kTag, "%u: blocked, the wiring is not confirmed (serial: wiring)", number());
  }
  if (c.buttonPin != kNoPin) {
    pinMode(c.buttonPin, INPUT_PULLUP);
    // A button that is already held only acts after it has been released.
    button_.reset(buttonPressed(), millis());
    if (button_.stable()) SC_LOGW(kTag, "GPIO %d reads pressed at startup (wiring?)", c.buttonPin);
  }
  return relayOk_;
}

void Light::loop(uint32_t nowMs) {
  if (hw_.buttonPin == kNoPin) return;
  if (button_.update(buttonPressed(), nowMs, cfg_->buttons.debounceMs) && button_.stable())
    command(on_ ? DeviceAction::Off : DeviceAction::On, 0, CommandSource::Button);
}

void Light::state(ChannelState& out) const {
  out = ChannelState{};
  out.capability = capability();
  out.name = config().name;  // a new name counts at once
  out.revision = revision_;
  out.lastSource = lastSource_;
  out.on = on_;
}

bool Light::command(DeviceAction action, float, CommandSource source) {
  const char* why = nullptr;
  if (!isSwitchAction(action)) why = "a light only knows on and off";
  else if (hw_.relayPin == kNoPin) why = "the relay pin is not set";
  else if (!relayOk_) why = "the wiring is not confirmed (serial: wiring)";
  else if (halted_) why = "the controller is about to restart";
  if (why) {
    SC_LOGW(kTag, "%u: ignored %s (%s), %s", number(), toString(action), toString(source), why);
    return false;
  }
  SC_LOGI(kTag, "%u: %s (%s)", number(), toString(action), toString(source));
  lastSource_ = source;
  const bool on = action == DeviceAction::On;
  write(on);
  if (on != on_) {
    on_ = on;
    ++revision_;
  }
  return true;
}

}  // namespace sc
