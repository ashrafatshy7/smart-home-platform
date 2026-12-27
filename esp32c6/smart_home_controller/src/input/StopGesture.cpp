#include "StopGesture.h"

#include "../core/Types.h"

namespace sc {

uint32_t StopGesture::heldMs(uint32_t nowMs) const { return phase_ == Phase::Held ? elapsedMs(nowMs, startMs_) : 0; }

StopGesture::Event StopGesture::update(bool a, bool b, uint32_t nowMs, bool settingUp) {
  switch (phase_) {
    case Phase::WaitRelease:
      if (!a && !b) phase_ = Phase::Idle;
      return Event::None;

    case Phase::Idle:
      if (a && b) {
        phase_ = Phase::Held;
        startMs_ = nowMs;
        ready_ = false;
        cancelDone_ = false;
        return Event::BothPressed;
      }
      return Event::None;

    case Phase::Held: {
      const uint32_t t = elapsedMs(nowMs, startMs_);
      // 10 s wins even if a button is let go in the same instant.
      if (t >= kSoftApMs) {
        phase_ = (!a && !b) ? Phase::Idle : Phase::WaitRelease;
        return Event::StartSoftAp;
      }
      const bool cancel = settingUp && !cancelDone_ && t >= kCancelMs;
      cancelDone_ |= t >= kCancelMs;
      if (!a || !b) {
        phase_ = (!a && !b) ? Phase::Idle : Phase::WaitRelease;
        if (t >= kSmartConfigMs) return Event::StartSmartConfig;
        return cancel ? Event::Cancel : Event::None;
      }
      if (cancel) return Event::Cancel;
      if (t >= kSmartConfigMs && !ready_) {
        ready_ = true;
        return Event::SmartConfigReady;
      }
      return Event::None;
    }
  }
  return Event::None;
}

const char* toString(StopGesture::Event e) {
  switch (e) {
    case StopGesture::Event::BothPressed: return "both pressed";
    case StopGesture::Event::SmartConfigReady: return "EZ mode ready";
    case StopGesture::Event::StartSmartConfig: return "start EZ mode";
    case StopGesture::Event::StartSoftAp: return "start AP mode";
    case StopGesture::Event::Cancel: return "end the Wi-Fi setup";
    case StopGesture::Event::None: break;
  }
  return "none";
}

}  // namespace sc
