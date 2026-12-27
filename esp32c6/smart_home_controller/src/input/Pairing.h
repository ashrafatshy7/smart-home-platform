#pragma once
// The buttons that start the Wi-Fi setup of this board. One line in
// smart_home_controller.ino:
//
//   Pairing pairing(19, 22);   // two buttons, held together
//   Pairing pairing(19);       // one button
//
// Each GPIO is a push button to GND: the STOP button of a shutter, which stays a normal
// STOP, or a button of its own (also the button of a light, which still switches it). Or the UP and DOWN buttons of one shutter that has no STOP
// button: it does not move while both are held. The times (5 s, 10 s) are in StopGesture.h.
//
// Like a Device, the constructor runs before setup() and only remembers the pins.
// ButtonManager checks them at the start and reads them.

#include <stdint.h>

#include "../core/Types.h"

namespace sc {

class Pairing {
 public:
  explicit Pairing(int8_t button, int8_t second = kNoPin) : button_(button), second_(second) {
    if (!inUse_) inUse_ = this;
    ++count_;
  }
  ~Pairing() {
    if (inUse_ == this) inUse_ = nullptr;
    --count_;
  }
  Pairing(const Pairing&) = delete;
  Pairing& operator=(const Pairing&) = delete;

  int8_t button() const { return button_; }
  int8_t second() const { return second_; }  // kNoPin: one button is enough

  // The line of the sketch, or nullptr. With more than one, the first.
  static const Pairing* inUse() { return inUse_; }
  static uint8_t count() { return count_; }

 private:
  inline static const Pairing* inUse_ = nullptr;
  inline static uint8_t count_ = 0;
  const int8_t button_;
  const int8_t second_;
};

}  // namespace sc
