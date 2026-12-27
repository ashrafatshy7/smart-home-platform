#pragma once
// The pins: how this board is physically wired. They are part of the settings, and a
// second copy is kept here, in its own NVS namespace, because losing pins that were
// changed in the settings is dangerous: other relays would be switched.
//
//  * The settings (ConfigStore) are the truth. This copy follows every save, and
//    is used when the settings are missing, damaged or rejected.
//  * A factory reset erases the settings and keeps this copy.
//  * Stored pins belong to the constructor they were stored with. When the relay pins
//    in the sketch change, the new ones are used. The same when a number is now another
//    kind of device.

#include <Arduino.h>

#include "Config.h"

namespace sc {

class WiringStore {
 public:
  // Copies the stored pins into cfg and returns the devices whose relay pins they have.
  static DeviceMask load(AppConfig& cfg);
  // Writes only when something changed.
  static bool save(const AppConfig& cfg);
  // Copies the pins of these devices (nothing else) from one configuration to
  // another, and with `board` also the pins that belong to no device.
  static void copy(const AppConfig& from, AppConfig& to, DeviceMask devices, bool board);

#if SC_SHUTTERS
  // Firmware before 3.4 did not store the pins of the constructors: it always had these
  // two shutters. False for any other number.
  static bool pinsBefore34(uint8_t index, Relays& relays, Buttons& buttons);
#endif
};

}  // namespace sc
