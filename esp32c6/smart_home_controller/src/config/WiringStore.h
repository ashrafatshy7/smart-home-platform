#pragma once
// The pins and the relay polarity: how this board is physically wired. They are
// part of the settings, and a second copy is kept here, in its own NVS namespace,
// because losing them is dangerous: with the wrong polarity a relay is on while
// the shutter rests, and "close" can switch both relays of a motor on together (and a
// light is on when it should be off).
//
//  * The settings (ConfigStore) are the truth. This copy follows every save, and
//    is used when the settings are missing, damaged or rejected.
//  * A factory reset erases the settings and keeps this copy.
//  * The wiring is known or unknown for each device on its own. With neither the
//    settings nor this copy, nobody knows how a device is wired: its relays stay
//    untouched until that was confirmed ("wiring confirm" on the serial console, or a
//    settings change that names the pins and polarity of its relays).
//  * Stored pins belong to the constructor they were stored with. When the relay pins
//    in the sketch change, the new ones are used, and the wiring is unknown again. The
//    same when a number is now another kind of device.

#include <Arduino.h>

#include "Config.h"

namespace sc {

class WiringStore {
 public:
  // Copies the stored wiring into cfg and returns the devices it is known for.
  static DeviceMask load(AppConfig& cfg);
  // Writes only when something changed. `known`: the devices whose wiring is known.
  static bool save(const AppConfig& cfg, DeviceMask known);
  // Copies pins and polarity of these devices (nothing else) from one configuration to
  // another, and with `board` also the pins that belong to no device.
  static void copy(const AppConfig& from, AppConfig& to, DeviceMask devices, bool board);

  // Firmware before 3.4 did not store the pins of the constructors: it always had these
  // two shutters. False for any other number.
  static bool pinsBefore34(uint8_t index, Relays& relays, Buttons& buttons);
};

}  // namespace sc
