#include "Shutter.h"

#include <math.h>

namespace sc {
namespace {

constexpr float kOpen = 100.0f;
constexpr float kClosed = 0.0f;
constexpr float kPositionTolerance = 0.5f;  // percent
constexpr float kUnknownShown = 50.0f;       // shown while unknown: neither open nor closed

float clampPct(float p) { return p < kClosed ? kClosed : p > kOpen ? kOpen : p; }

int8_t dirOf(MotorCommand c) { return static_cast<int8_t>(directionOf(c)); }

}  // namespace

void Shutter::begin(uint8_t index, const ShutterConfig* cfg, MotorDriver* driver, float position, bool known,
                    uint32_t nowMs) {
  index_ = index;
  cfg_ = cfg;
  driver_ = driver;
  known_ = known && isfinite(position);
  position_ = known_ ? clampPct(position) : kUnknownShown;
  seg_ = Segment{0, nowMs, position_, 1};
  pending_ = false;
  goal_ = Goal::None;
  updateRevision();
}

uint32_t Shutter::travelMs(int8_t dir) const {
  const uint32_t t = dir > 0 ? cfg_->travelUpMs : cfg_->travelDownMs;
  return t ? t : 1;
}

float Shutter::positionAt(uint32_t t) const {
  if (seg_.dir == 0) return seg_.from;
  const float moved = kOpen * static_cast<float>(elapsedMs(t, seg_.sinceMs)) / static_cast<float>(seg_.travelMs);
  return clampPct(seg_.from + seg_.dir * moved);
}

void Shutter::startSegment(int8_t dir, uint32_t atMs) {
  float from = positionAt(atMs);
  // Unknown: count from the far end, so the movement surely reaches the near one.
  if (!known_ && dir != 0) from = dir > 0 ? kClosed : kOpen;
  seg_ = Segment{dir, atMs, from, dir ? travelMs(dir) : 1};
}

void Shutter::issue(MotorCommand cmd, uint32_t nowMs) {
  driver_->command(cmd, nowMs);
  pending_ = true;
  pendingDir_ = dirOf(cmd);
  // Reversing: the motor is off from now until the driver starts it again.
  if (seg_.dir != 0 && pendingDir_ != seg_.dir) startSegment(0, nowMs);
}

// Up / Down, unless it is already running (or about to run) that way: repeating a
// command must not start the end overrun again.
void Shutter::move(MotorCommand cmd, uint32_t nowMs) {
  if ((pending_ ? pendingDir_ : seg_.dir) != dirOf(cmd)) issue(cmd, nowMs);
}

bool Shutter::alreadyAt(ShutterAction action, uint32_t nowMs) const {
  if (!known_ || !idle()) return false;  // moving (or about to): a command may still change that
  const float cur = positionAt(nowMs);
  if (action == ShutterAction::Open) return cur >= kOpen - kPositionTolerance;
  if (action == ShutterAction::Close) return cur <= kClosed + kPositionTolerance;
  return false;
}

bool Shutter::command(ShutterAction action, float position, uint32_t nowMs) {
  if (action == ShutterAction::SetPosition) {
    if (!isfinite(position)) return false;
    const float p = clampPct(position);
    if (p >= kOpen - kPositionTolerance) action = ShutterAction::Open;
    else if (p <= kClosed + kPositionTolerance) action = ShutterAction::Close;
  }
  // Already fully open / fully closed and still: leave the relays alone.
  if (alreadyAt(action, nowMs)) return false;

  switch (action) {
    case ShutterAction::Open:
      goal_ = Goal::Endpoint;
      target_ = kOpen;
      move(MotorCommand::Up, nowMs);
      break;
    case ShutterAction::Close:
      goal_ = Goal::Endpoint;
      target_ = kClosed;
      move(MotorCommand::Down, nowMs);
      break;
    case ShutterAction::Stop:
      goal_ = Goal::None;
      issue(MotorCommand::Stop, nowMs);
      break;
    case ShutterAction::SetPosition: {
      const float p = clampPct(position);  // strictly between the ends (see above)
      if (!known_) {
        // To an end first (the one it is already going to, otherwise up); handleGoal
        // goes on to the target from there.
        goal_ = Goal::Position;
        target_ = p;
        if ((pending_ ? pendingDir_ : seg_.dir) == 0) move(MotorCommand::Up, nowMs);
        break;
      }
      const float cur = positionAt(nowMs);
      const int8_t moving = pending_ ? pendingDir_ : seg_.dir;
      if (fabsf(p - cur) < kPositionTolerance) {
        goal_ = Goal::None;
        if (moving != 0) issue(MotorCommand::Stop, nowMs);
        break;
      }
      goal_ = Goal::Position;
      target_ = p;
      move(p > cur ? MotorCommand::Up : MotorCommand::Down, nowMs);
      break;
    }
  }
  loop(nowMs);
  return true;
}

void Shutter::setKnownPosition(float position, uint32_t nowMs) {
  if (!isfinite(position)) return;
  const float p = clampPct(position);
  seg_ = Segment{seg_.dir, nowMs, p, seg_.travelMs};
  position_ = p;
  known_ = true;
  updateRevision();
}

void Shutter::loop(uint32_t nowMs) {
  driver_->loop(nowMs);

  const uint32_t eff = driver_->effectiveAtMs();
  if (pending_) {
    if (eff != 0 && timeReached(nowMs, eff)) {
      // What really happened: the driver may have dropped the movement.
      startSegment(static_cast<int8_t>(driver_->activeDirection()), eff);
      pending_ = false;
      if (seg_.dir == 0) goal_ = Goal::None;
    }
  } else if (seg_.dir != 0 && driver_->activeDirection() == Direction::None) {
    startSegment(0, eff ? eff : nowMs);  // switched off by the driver (safety limit)
    goal_ = Goal::None;
  }
  position_ = positionAt(nowMs);
  if (!pending_ && seg_.dir != 0) handleGoal(nowMs);
  updateRevision();
}

void Shutter::handleGoal(uint32_t nowMs) {
  const int8_t dir = seg_.dir;
  if (goal_ == Goal::Position && known_) {
    const float remaining = dir > 0 ? target_ - position_ : position_ - target_;
    if (remaining <= 0.0f) {
      goal_ = Goal::None;
      issue(MotorCommand::Stop, nowMs);
    }
    return;
  }

  // Moving towards an end position (Open/Close, no goal, or finding the position).
  const float end = dir > 0 ? kOpen : kClosed;
  if (position_ != end) return;
  const float distance = dir > 0 ? kOpen - seg_.from : seg_.from - kClosed;
  const uint32_t reachedAt = seg_.sinceMs + static_cast<uint32_t>(distance * seg_.travelMs / kOpen);
  if (timeReached(nowMs, reachedAt + cfg_->endOverrunMs)) {
    // Run a little longer than computed so the shutter really reaches its end.
    known_ = true;
    if (goal_ == Goal::Position) {  // the position is known now: on to the target
      issue(dir > 0 ? MotorCommand::Down : MotorCommand::Up, nowMs);
      return;
    }
    goal_ = Goal::None;
    issue(MotorCommand::Stop, nowMs);
  }
}

Shutter::Motion Shutter::motion() const {
  const int8_t d = pending_ ? pendingDir_ : seg_.dir;
  return d > 0 ? Motion::Opening : d < 0 ? Motion::Closing : Motion::Idle;
}

uint8_t Shutter::positionPercent() const { return static_cast<uint8_t>(lroundf(position_)); }

const char* Shutter::stateName() const {
  switch (motion()) {
    case Motion::Opening: return "opening";
    case Motion::Closing: return "closing";
    case Motion::Idle: break;
  }
  const uint8_t p = positionPercent();
  if (!known_) return "stopped";
  if (p >= 100) return "open";
  if (p == 0) return "closed";
  return "stopped";
}

void Shutter::updateRevision() {
  const int pct = positionPercent();
  const Motion m = motion();
  if (pct != lastReportedPct_ || m != lastReportedMotion_ || known_ != lastReportedKnown_) {
    lastReportedKnown_ = known_;
    lastReportedPct_ = pct;
    lastReportedMotion_ = m;
    ++revision_;
  }
}

}  // namespace sc
