#include "ShutterController.h"
#if SC_SHUTTERS

namespace sc {

void ShutterController::applyTiming() {
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (Shutter* s = Shutter::at(i)) s->applyTiming();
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

}  // namespace sc

#endif  // SC_SHUTTERS
