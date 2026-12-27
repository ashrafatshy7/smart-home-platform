#pragma once
// How a shutter's motor is actually moved (the relays; a fake in the host tests).

#include "../core/Types.h"
#if SC_SHUTTERS

#include <stdint.h>

namespace sc {

class MotorDriver {
 public:
  virtual ~MotorDriver() = default;

  virtual bool begin() = 0;
  virtual void command(MotorCommand cmd, uint32_t nowMs) = 0;
  virtual void loop(uint32_t nowMs) { (void)nowMs; }

  // millis() at which the most recent command took effect at the motor, or 0
  // while it is still pending (relay dead time). A driver that switched the motor
  // off by itself (safety limit) reports that moment. Used to keep the position
  // estimate in step with the real motor.
  virtual uint32_t effectiveAtMs() const = 0;
  // Direction the motor is currently powered in (as far as the driver knows): None
  // during the dead time, and after the driver dropped or cut a movement.
  virtual Direction activeDirection() const = 0;
};

}  // namespace sc

#endif  // SC_SHUTTERS
