#pragma once
// What concerns more than one shutter: commands for all of them, and their timing. The
// shutters themselves are devices with their own rules, see Shutter.h; the original
// remotes are in ../rf/RemoteControl.h.

#include "../core/Types.h"
#if SC_SHUTTERS

#include "Shutter.h"

namespace sc {

class ShutterController {
 public:
  void begin() { Shutter::forgetRemoved(); }

  // index may be kAllShutters; `except` skips one shutter (long press "all"). False when
  // it was refused, or there is no such shutter.
  bool command(uint8_t index, DeviceAction action, float position, CommandSource source,
               uint8_t except = kAllShutters);
  void applyTiming();
};

}  // namespace sc

#endif  // SC_SHUTTERS
