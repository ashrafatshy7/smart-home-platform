#include "ShutterController.h"

#include <memory>
#include <new>

#include "../core/Log.h"

namespace sc {
namespace {

constexpr const char* kTag = "shutter";
constexpr uint32_t kLearnPressTimeoutMs = 30000;
constexpr uint32_t kLearnReleaseTimeoutMs = 3000;  // the release code follows within ~1-2 s

}  // namespace

void ShutterController::begin(AppConfig& cfg, ConfigStore& store) {
  cfg_ = &cfg;
  store_ = &store;
  Shutter::forgetRemoved();
}

void ShutterController::applyTiming() {
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (Shutter* s = Shutter::at(i)) s->applyTiming();
}

void ShutterController::setLearnMessage(const char* message) {
  strlcpy(learn_.message, message, sizeof(learn_.message));
  ++learnRevision_;
}

void ShutterController::loop(uint32_t nowMs) {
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

bool ShutterController::command(uint8_t index, DeviceAction action, float position, CommandSource source,
                                uint8_t except) {
  if (index != kAllShutters) {
    Shutter* s = Shutter::at(index);
    return s && s->command(action, position, source);
  }
  bool any = false;
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (Shutter* s = i != except ? Shutter::at(i) : nullptr) any |= s->command(action, position, source);
  return any;
}

bool ShutterController::identify(uint64_t code, uint8_t& shutter, MotorCommand& button, bool& isRelease) const {
  const uint32_t id = aok::remoteIdOf(code);
  const uint16_t ch = aok::channelOf(code);
  const int16_t cmd = aok::commandOf(code);
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!Shutter::at(i)) continue;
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
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!Shutter::at(i)) continue;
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
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!Shutter::at(i)) continue;
    const RemoteCodes& r = cfg_->shutters[i].rf;
    if (!r.listen || r.stop == kNoCode || r.stop != cmd || r.remoteId != id || r.channel != channel) continue;
    command(i, DeviceAction::Stop, 0, CommandSource::Remote);
    any = true;
  }
  return any;
}

// A code that a STOP button of any shutter sends (also when it is released).
bool ShutterController::isStopCode(uint32_t id, uint16_t channel, uint8_t cmd) const {
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (!Shutter::at(i)) continue;
    const RemoteCodes& r = cfg_->shutters[i].rf;
    if (remoteConfigured(r) && r.remoteId == id && r.channel == channel && (r.stop == cmd || r.stopRelease == cmd)) return true;
  }
  return false;
}

// ------------------------------------------------------------ learning

bool ShutterController::startLearn(uint8_t shutter, MotorCommand button, uint32_t nowMs) {
  if (!Shutter::at(shutter)) return false;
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

}  // namespace sc
