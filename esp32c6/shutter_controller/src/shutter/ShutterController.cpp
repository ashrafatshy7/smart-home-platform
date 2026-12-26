#include "ShutterController.h"

#include <math.h>

#include <memory>
#include <new>

#include "../core/Log.h"

namespace sc {
namespace {

constexpr const char* kTag = "shutter";
constexpr const char* kPosNamespace = "sc_pos";
constexpr uint32_t kLearnPressTimeoutMs = 30000;
constexpr uint32_t kLearnReleaseTimeoutMs = 3000;  // the release code follows within ~1-2 s
constexpr uint32_t kRelaySafetyMarginMs = 5000;
constexpr uint32_t kSaveRetryMs = 60000;

void key(char* out, size_t cap, uint8_t i) { snprintf(out, cap, "p%u", static_cast<unsigned>(i)); }

}  // namespace

bool ShutterController::begin(AppConfig& cfg, ConfigStore& store) {
  cfg_ = &cfg;
  store_ = &store;
  prefsOk_ = prefs_.begin(kPosNamespace, false);
  if (!prefsOk_) SC_LOGE(kTag, "Cannot open NVS: positions are not kept across restarts");

  const uint32_t now = millis();
  bool allOk = true;
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    ShutterConfig& sc = cfg.shutters[i];
    relays_[i].configure(sc.relay, relayMaxOnMs(sc), sc.name);
    // Unknown wiring: the pins are not touched at all. A guess could switch both
    // relays of a motor on.
    relaysOk_[i] = store.wiringKnown() && relays_[i].begin();
    if (!store.wiringKnown()) SC_LOGE(kTag, "%u: blocked, the wiring is not confirmed (serial: wiring)", i + 1);
    allOk &= relaysOk_[i];

    char k[8];
    key(k, sizeof(k), i);
    const float pos = prefsOk_ && prefs_.isKey(k) ? prefs_.getFloat(k, NAN) : NAN;
    const bool known = pos >= 0.0f && pos <= 100.0f;  // false for NAN
    shutters_[i].begin(i, &sc, &relays_[i], pos, known, now);
    unsaved_[i] = false;
    SC_LOGI(kTag, "%u: \"%s\" up %.1f s, down %.1f s", i + 1, sc.name, sc.travelUpMs / 1000.0f, sc.travelDownMs / 1000.0f);
    if (known) SC_LOGI(kTag, "%u: position %.0f %%", i + 1, pos);
    else SC_LOGW(kTag, "%u: position unknown until it was fully opened or closed", i + 1);
  }
  return allOk;
}

uint32_t ShutterController::relayMaxOnMs(const ShutterConfig& sc) const {
  const uint32_t longest = sc.travelUpMs > sc.travelDownMs ? sc.travelUpMs : sc.travelDownMs;
  return longest + sc.endOverrunMs + kRelaySafetyMarginMs;
}

void ShutterController::applyTiming() {
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const ShutterConfig& sc = cfg_->shutters[i];
    relays_[i].setTiming(sc.relay.deadTimeMs, relayMaxOnMs(sc));
  }
}

void ShutterController::setLearnMessage(const char* message) {
  strlcpy(learn_.message, message, sizeof(learn_.message));
  ++learnRevision_;
}

void ShutterController::loop(uint32_t nowMs) {
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    shutters_[i].loop(nowMs);
    persist(i);
  }
  if (learnStage_ != LearnStage::Idle && timeReached(nowMs, learnDeadlineMs_)) {
    if (learnStage_ == LearnStage::WaitPress) {
      finishLearn("Timed out: no remote code received");
    } else {
      // No release code arrived: some remotes have none. Keep the button code.
      finishLearn(storeLearned(kNoCode) ? "Learned the button code (no release code was received)"
                                        : "Not learned: saving to flash failed");
    }
  }
}

bool ShutterController::command(uint8_t index, ShutterAction action, float position, CommandSource source,
                                uint8_t except) {
  if (index == kAllShutters) {
    bool any = false;
    for (uint8_t i = 0; i < kShutterCount; ++i)
      if (i != except) any |= command(i, action, position, source);
    return any;
  }
  if (index >= kShutterCount) return false;
  if (!relaysOk_[index]) {
    const RelayConfig& r = cfg_->shutters[index].relay;
    SC_LOGW(kTag, "%u: ignored %s, %s", index + 1, toString(action),
            r.upPin == kNoPin || r.downPin == kNoPin ? "a relay pin is not set"
                                                     : "the wiring is not confirmed (serial: wiring)");
    return false;
  }
  if (action == ShutterAction::Stop) {
    ++stops_[index];
  } else if (halted_ || held_[index]) {
    SC_LOGW(kTag, "%u: ignored %s (%s), %s", index + 1, toString(action), toString(source),
            halted_ ? "the controller is about to restart" : "its buttons hold it (STOP, or UP and DOWN together)");
    return false;
  }
  if (action == ShutterAction::SetPosition && !(position >= 0.0f && position <= 100.0f)) {
    SC_LOGW(kTag, "%u: ignored a position that is not 0..100 (%s)", index + 1, toString(source));
    return false;
  }
  if (action == ShutterAction::SetPosition)
    SC_LOGI(kTag, "%u: set position %.0f %% (%s)", index + 1, position, toString(source));
  else
    SC_LOGI(kTag, "%u: %s (%s)", index + 1, toString(action), toString(source));
  lastSource_[index] = source;
  if (!shutters_[index].command(action, position, millis()))
    SC_LOGI(kTag, "%u: already fully %s, relays not switched", index + 1,
            shutters_[index].positionPercent() >= 50 ? "open" : "closed");
  if (shutters_[index].motion() != Shutter::Motion::Idle) forgetSaved(index);
  return true;  // accepted: nothing to do is not an error for the caller
}

void ShutterController::calibrate(uint8_t index, float position) {
  if (index >= kShutterCount || !(position >= 0.0f && position <= 100.0f)) return;
  shutters_[index].setKnownPosition(position, millis());
  unsaved_[index] = true;
  saveRetryAtMs_[index] = millis();
  persist(index);  // or after the running movement
  SC_LOGI(kTag, "%u: position set to %.0f %%", index + 1, position);
}

bool ShutterController::identify(uint64_t code, uint8_t& shutter, MotorCommand& button, bool& isRelease) const {
  const uint32_t id = aok::remoteIdOf(code);
  const uint16_t ch = aok::channelOf(code);
  const int16_t cmd = aok::commandOf(code);
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const RemoteCodes& r = cfg_->shutters[i].rf;
    if (!remoteConfigured(r) || r.remoteId != id || r.channel != ch) continue;
    const struct {
      int16_t code;
      MotorCommand button;
      bool release;
    } table[] = {
        {r.up, MotorCommand::Up, false},     {r.stop, MotorCommand::Stop, false},
        {r.down, MotorCommand::Down, false}, {r.upRelease, MotorCommand::Up, true},
        {r.stopRelease, MotorCommand::Stop, true}, {r.downRelease, MotorCommand::Down, true},
    };
    for (const auto& t : table) {
      if (t.code != kNoCode && t.code == cmd) {
        shutter = i;
        button = t.button;
        isRelease = t.release;
        return true;
      }
    }
  }
  return false;
}

void ShutterController::onRfCode(const RfEvent& e) {
  if (learnStage_ != LearnStage::Idle) {
    // A STOP that is already known also works while a button is learned.
    stopByRemote(aok::remoteIdOf(e.code), aok::channelOf(e.code), aok::commandOf(e.code));
    learnCode(e.code, e.atMs);
    return;
  }
  const uint32_t id = aok::remoteIdOf(e.code);
  const uint16_t ch = aok::channelOf(e.code);
  const int16_t cmd = aok::commandOf(e.code);
  // STOP first, and a code that stops one shutter never moves another.
  if (stopByRemote(id, ch, cmd)) return;
  // A remote may be shared by several shutters, so check them all.
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const RemoteCodes& r = cfg_->shutters[i].rf;
    if (!r.listen || !remoteConfigured(r) || r.remoteId != id || r.channel != ch) continue;
    MotorCommand button;
    if (cmd == r.up) button = MotorCommand::Up;
    else if (cmd == r.down) button = MotorCommand::Down;
    else continue;  // a release code, or a button that is not mapped
    command(i, actionOf(button), 0, CommandSource::Remote);
  }
}

bool ShutterController::stopByRemote(uint32_t id, uint16_t channel, int16_t cmd) {
  bool any = false;
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    const RemoteCodes& r = cfg_->shutters[i].rf;
    if (!r.listen || r.stop == kNoCode || r.stop != cmd || r.remoteId != id || r.channel != channel) continue;
    command(i, ShutterAction::Stop, 0, CommandSource::Remote);
    any = true;
  }
  return any;
}

// A code that a STOP button of either shutter sends (also when it is released).
bool ShutterController::isStopCode(uint32_t id, uint16_t channel, uint8_t cmd) const {
  for (const ShutterConfig& s : cfg_->shutters) {
    const RemoteCodes& r = s.rf;
    if (remoteConfigured(r) && r.remoteId == id && r.channel == channel && (r.stop == cmd || r.stopRelease == cmd)) return true;
  }
  return false;
}

// ------------------------------------------------------------ learning

bool ShutterController::startLearn(uint8_t shutter, MotorCommand button, uint32_t nowMs) {
  if (shutter >= kShutterCount) return false;
  learn_.active = true;
  learn_.shutter = shutter;
  learn_.button = button;
  char msg[sizeof(learn_.message)];
  snprintf(msg, sizeof(msg), "Press and release %s on the remote for %s", toString(button),
           cfg_->shutters[shutter].name);
  setLearnMessage(msg);
  learnStage_ = LearnStage::WaitPress;
  learnDeadlineMs_ = nowMs + kLearnPressTimeoutMs;
  SC_LOGI(kTag, "Learn: %s", learn_.message);
  return true;
}

void ShutterController::cancelLearn() {
  if (learnStage_ != LearnStage::Idle) finishLearn("Cancelled");
}

void ShutterController::learnCode(uint64_t code, uint32_t nowMs) {
  const uint32_t id = aok::remoteIdOf(code);
  const uint16_t ch = aok::channelOf(code);
  const uint8_t cmd = aok::commandOf(code);

  if (learnStage_ == LearnStage::WaitPress) {
    if (learn_.button != MotorCommand::Stop && isStopCode(id, ch, cmd)) {
      char msg[sizeof(learn_.message)];
      snprintf(msg, sizeof(msg), "That is a STOP button. Press %s on the remote for %s (if it is wrong, learn STOP first)",
               toString(learn_.button), cfg_->shutters[learn_.shutter].name);
      setLearnMessage(msg);
      return;
    }
    learnRemoteId_ = id;
    learnChannel_ = ch;
    learnPress_ = cmd;
    learnStage_ = LearnStage::WaitRelease;
    learnDeadlineMs_ = nowMs + kLearnReleaseTimeoutMs;
    char msg[sizeof(learn_.message)];
    snprintf(msg, sizeof(msg), "Got %02X from remote %06lX, waiting for the release code", cmd,
             static_cast<unsigned long>(id));
    setLearnMessage(msg);
    return;
  }
  if (id != learnRemoteId_ || ch != learnChannel_ || cmd == learnPress_) return;  // another remote, or a repeat

  if (!storeLearned(cmd)) {
    finishLearn("Not learned: saving to flash failed");
    return;
  }
  char msg[96];
  snprintf(msg, sizeof(msg), "Learned %s: remote %06lX channel %04X, code %02X, release %02X", toString(learn_.button),
           static_cast<unsigned long>(id), ch, learnPress_, cmd);
  finishLearn(msg);
}

// The new codes are used only once they are saved.
bool ShutterController::storeLearned(int16_t release) {
  std::unique_ptr<AppConfig> next(new (std::nothrow) AppConfig(*cfg_));
  if (!next) return false;
  RemoteCodes& r = next->shutters[learn_.shutter].rf;
  // Another remote than before: its old codes do not apply any more.
  if (r.remoteId != learnRemoteId_ || r.channel != learnChannel_)
    r.up = r.upRelease = r.stop = r.stopRelease = r.down = r.downRelease = kNoCode;
  r.remoteId = learnRemoteId_;
  r.channel = learnChannel_;
  switch (learn_.button) {
    case MotorCommand::Up: r.up = learnPress_; r.upRelease = release; break;
    case MotorCommand::Down: r.down = learnPress_; r.downRelease = release; break;
    case MotorCommand::Stop: r.stop = learnPress_; r.stopRelease = release; break;
  }
  if (!store_->save(*next)) return false;
  cfg_->shutters[learn_.shutter].rf = r;
  return true;
}

void ShutterController::finishLearn(const char* message) {
  setLearnMessage(message);
  learn_.active = false;
  learnStage_ = LearnStage::Idle;
  SC_LOGI(kTag, "Learn: %s", message);
}

// ------------------------------------------------------------ safety

bool ShutterController::setHeld(uint8_t index, bool held) {
  if (index >= kShutterCount || held_[index] == held) return false;
  held_[index] = held;
  if (held) command(index, ShutterAction::Stop, 0, CommandSource::Button);
  return held;
}

void ShutterController::halt(const char* why) {
  halted_ = true;
  for (uint8_t i = 0; i < kShutterCount; ++i) {
    if (!shutters_[i].idle()) {
      SC_LOGW(kTag, "%u: stopped (%s)", i + 1, why);
      ++stops_[i];
      shutters_[i].command(ShutterAction::Stop, 0, millis());
      shutters_[i].loop(millis() + 1);  // the stop may carry the next millisecond
    }
    persist(i);
  }
}

// ------------------------------------------------------------ persistence

// The moment a movement starts. When it fails the shutter still moves, otherwise worn-out
// flash would also disable the buttons on the wall; only a power cut during this
// movement then leaves a wrong position.
void ShutterController::forgetSaved(uint8_t i) {
  if (unsaved_[i] || !prefsOk_) return;
  unsaved_[i] = true;
  saveRetryAtMs_[i] = millis();
  char k[8];
  key(k, sizeof(k), i);
  if (prefs_.isKey(k) && !prefs_.remove(k))
    SC_LOGE(kTag, "%u: the saved position could not be cleared; a power cut now would leave a wrong one", i + 1);
}

// After a movement: only a position that is known.
void ShutterController::persist(uint8_t i) {
  const Shutter& s = shutters_[i];
  if (!prefsOk_ || !unsaved_[i] || !s.idle() || !s.positionKnown()) return;
  if (!timeReached(millis(), saveRetryAtMs_[i])) return;
  char k[8];
  key(k, sizeof(k), i);
  if (prefs_.putFloat(k, s.position()) == sizeof(float)) {
    unsaved_[i] = false;
    return;
  }
  SC_LOGE(kTag, "%u: saving the position failed, trying again in a minute", i + 1);
  saveRetryAtMs_[i] = millis() + kSaveRetryMs;
}

void ShutterController::erasePositions() {
  if (prefsOk_) prefs_.clear();
  prefsOk_ = false;  // nothing is written any more until the restart
}

}  // namespace sc
