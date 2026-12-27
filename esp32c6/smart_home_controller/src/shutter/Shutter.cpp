#include "Shutter.h"

#include <math.h>

#include "../config/ConfigStore.h"
#include "../config/Defaults.h"
#include "../core/Log.h"

namespace sc {
namespace {

constexpr const char* kTag = "shutter";
constexpr const char* kPosNamespace = "sc_pos";
constexpr uint32_t kRelaySafetyMarginMs = 5000;
constexpr uint32_t kSaveRetryMs = 60000;

struct Key {
  char text[8];
  explicit Key(uint8_t index) { snprintf(text, sizeof(text), "p%u", static_cast<unsigned>(index)); }
};

}  // namespace

Shutter* Shutter::at(int index) {
  Device* d = find(index + 1);
  return d && d->capability() == Capability::Cover ? static_cast<Shutter*>(d) : nullptr;
}

void Shutter::forgetRemoved() {
  Preferences prefs;
  if (!prefs.begin(kPosNamespace, false)) return;
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const Key k(i);
    if (!at(i) && prefs.isKey(k.text)) prefs.remove(k.text);
  }
  prefs.end();
}

void Shutter::addDefaults(AppConfig& cfg) const {
  makeDefaultShutter(cfg.shutters[index()], index(), codeRelays_, codeButtons_);
}

bool Shutter::begin(const Context& ctx) {
  cfg_ = &ctx.cfg->shutters[index()];
  if (!cfg_->present) {  // its pins cannot be used: ConfigStore said why
    leave();
    return false;
  }
  prefsOk_ = prefs_.begin(kPosNamespace, false);
  if (!prefsOk_) SC_LOGE(kTag, "Cannot open NVS: positions are not kept across restarts");

  relays_.configure(cfg_->relay, relayMaxOnMs(), cfg_->name);
  // Unknown wiring: the pins are not touched at all. A guess could switch both
  // relays of a motor on.
  const bool known = ctx.store->wiringKnown(index());
  relaysOk_ = known && relays_.begin();
  if (!known) SC_LOGE(kTag, "%u: blocked, the wiring is not confirmed (serial: wiring)", number());

  const Key k(index());
  const float pos = prefsOk_ && prefs_.isKey(k.text) ? prefs_.getFloat(k.text, NAN) : NAN;
  const bool posKnown = pos >= 0.0f && pos <= 100.0f;  // false for NAN
  model_.begin(index(), cfg_, &relays_, pos, posKnown, millis());
  unsaved_ = false;
  SC_LOGI(kTag, "%u: \"%s\" up %.1f s, down %.1f s", number(), cfg_->name, cfg_->travelUpMs / 1000.0f,
          cfg_->travelDownMs / 1000.0f);
  if (posKnown) SC_LOGI(kTag, "%u: position %.0f %%", number(), pos);
  else SC_LOGW(kTag, "%u: position unknown until it was fully opened or closed", number());
  return relaysOk_;
}

uint32_t Shutter::relayMaxOnMs() const {
  const uint32_t longest = cfg_->travelUpMs > cfg_->travelDownMs ? cfg_->travelUpMs : cfg_->travelDownMs;
  return longest + cfg_->endOverrunMs + kRelaySafetyMarginMs;
}

void Shutter::applyTiming() { relays_.setTiming(cfg_->relay.deadTimeMs, relayMaxOnMs()); }

void Shutter::loop(uint32_t nowMs) {
  model_.loop(nowMs);
  persist();
}

void Shutter::state(ChannelState& out) const {
  out = ChannelState{};
  out.capability = capability();
  out.name = cfg_->name;
  out.revision = model_.revision();
  out.lastSource = lastSource_;
  out.position = model_.position();
  out.positionEstimated = true;  // computed from the travel times; there is no position sensor
  out.positionKnown = model_.positionKnown();
  switch (model_.motion()) {
    case ShutterModel::Motion::Opening: out.motion = ChannelMotion::Opening; break;
    case ShutterModel::Motion::Closing: out.motion = ChannelMotion::Closing; break;
    default: out.motion = ChannelMotion::Idle; break;
  }
  out.hasTarget = model_.hasTarget();
  out.target = model_.target();
  out.stateName = model_.stateName();
}

bool Shutter::command(DeviceAction action, float position, CommandSource source) {
  if (isSwitchAction(action)) {
    SC_LOGW(kTag, "%u: ignored %s (%s), a shutter is not a light", number(), toString(action), toString(source));
    return false;
  }
  if (!relaysOk_) {
    const RelayConfig& r = cfg_->relay;
    SC_LOGW(kTag, "%u: ignored %s, %s", number(), toString(action),
            r.upPin == kNoPin || r.downPin == kNoPin ? "a relay pin is not set"
                                                     : "the wiring is not confirmed (serial: wiring)");
    return false;
  }
  if (action == DeviceAction::Stop) {
    ++stops_;
  } else if (halted_ || held_) {
    SC_LOGW(kTag, "%u: ignored %s (%s), %s", number(), toString(action), toString(source),
            halted_ ? "the controller is about to restart" : "its buttons hold it (STOP, or UP and DOWN together)");
    return false;
  }
  if (action == DeviceAction::SetPosition && !(position >= 0.0f && position <= 100.0f)) {
    SC_LOGW(kTag, "%u: ignored a position that is not 0..100 (%s)", number(), toString(source));
    return false;
  }
  if (action == DeviceAction::SetPosition)
    SC_LOGI(kTag, "%u: set position %.0f %% (%s)", number(), position, toString(source));
  else
    SC_LOGI(kTag, "%u: %s (%s)", number(), toString(action), toString(source));
  lastSource_ = source;
  if (!model_.command(action, position, millis()))
    SC_LOGI(kTag, "%u: already fully %s, relays not switched", number(), model_.positionPercent() >= 50 ? "open" : "closed");
  if (model_.motion() != ShutterModel::Motion::Idle) forgetSaved();
  return true;  // accepted: nothing to do is not an error for the caller
}

void Shutter::calibrate(float position) {
  if (!(position >= 0.0f && position <= 100.0f)) return;
  model_.setKnownPosition(position, millis());
  unsaved_ = true;
  saveRetryAtMs_ = millis();
  persist();  // or after the running movement
  SC_LOGI(kTag, "%u: position set to %.0f %%", number(), position);
}

// ------------------------------------------------------------ safety

bool Shutter::setHeld(bool held) {
  if (held_ == held) return false;
  held_ = held;
  if (held) command(DeviceAction::Stop, 0, CommandSource::Button);
  return held;
}

void Shutter::halt(const char* why) {
  halted_ = true;
  if (!model_.idle()) {
    SC_LOGW(kTag, "%u: stopped (%s)", number(), why);
    ++stops_;
    model_.command(DeviceAction::Stop, 0, millis());
    model_.loop(millis() + 1);  // the stop may carry the next millisecond
  }
  persist();
}

// ------------------------------------------------------------ persistence

// The moment a movement starts. When it fails the shutter still moves, otherwise worn-out
// flash would also disable the buttons on the wall; only a power cut during this
// movement then leaves a wrong position.
void Shutter::forgetSaved() {
  if (unsaved_ || !prefsOk_) return;
  unsaved_ = true;
  saveRetryAtMs_ = millis();
  const Key k(index());
  if (prefs_.isKey(k.text) && !prefs_.remove(k.text))
    SC_LOGE(kTag, "%u: the saved position could not be cleared; a power cut now would leave a wrong one", number());
}

// After a movement: only a position that is known.
void Shutter::persist() {
  if (!prefsOk_ || !unsaved_ || !model_.idle() || !model_.positionKnown()) return;
  if (!timeReached(millis(), saveRetryAtMs_)) return;
  if (prefs_.putFloat(Key(index()).text, model_.position()) == sizeof(float)) {
    unsaved_ = false;
    return;
  }
  SC_LOGE(kTag, "%u: saving the position failed, trying again in a minute", number());
  saveRetryAtMs_ = millis() + kSaveRetryMs;
}

void Shutter::eraseSaved() {
  const Key k(index());
  if (prefsOk_ && prefs_.isKey(k.text)) prefs_.remove(k.text);
  prefsOk_ = false;  // nothing is written any more until the restart
}

}  // namespace sc
