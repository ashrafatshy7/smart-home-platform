#pragma once
// The Wi-Fi configuration gesture: the pairing buttons of the sketch (Pairing.h, usually
// two STOP buttons) held together. Pure C++ (host-tested); it only reads the debounced
// levels, so a STOP button keeps its normal function at all times. A single pairing
// button is passed as both a and b: then "both" below is that one button.
//
//   both held < 5 s, then released     nothing (normal STOP presses)
//   both held 5 s                      SmartConfigReady (LED feedback)
//   released between 5 s and 10 s     StartSmartConfig (ESPTouch V2, "EZ mode")
//   both still held at 10 s            StartSoftAp at once (no SmartConfig first)
//
// While the Wi-Fi setup is running, 2 s end it at once (Cancel), without a release.
// Holding on works as above: a new device opens AP mode by itself, and the 5 s for EZ
// mode must still start EZ mode there.
//
// The time is measured from the moment the second button went down. After any
// outcome both buttons must be released before a new gesture is accepted, so
// holding on past 10 s triggers nothing more. One of two buttons never triggers.

#include <stdint.h>

namespace sc {

class StopGesture {
 public:
  enum class Event : uint8_t { None, BothPressed, SmartConfigReady, StartSmartConfig, StartSoftAp, Cancel };

  static constexpr uint32_t kCancelMs = 2000;
  static constexpr uint32_t kSmartConfigMs = 5000;
  static constexpr uint32_t kSoftApMs = 10000;

  // a, b: debounced button levels (true = pressed). settingUp: EZ or AP mode is on.
  // At most one event per call.
  Event update(bool a, bool b, uint32_t nowMs, bool settingUp = false);

  // True from SmartConfigReady until the buttons are released (LED feedback).
  bool readyShown() const { return phase_ == Phase::Held && ready_; }
  bool held() const { return phase_ == Phase::Held; }
  uint32_t heldMs(uint32_t nowMs) const;

 private:
  enum class Phase : uint8_t { WaitRelease, Idle, Held };
  Phase phase_ = Phase::WaitRelease;  // a button held at boot must be released first
  uint32_t startMs_ = 0;
  bool ready_ = false;
  bool cancelDone_ = false;  // the 2 s of this hold have passed
};

const char* toString(StopGesture::Event e);

}  // namespace sc
