#pragma once
// The pins and the relay polarity: how this board is physically wired. They are
// part of the settings, and a second copy is kept here, in its own NVS namespace,
// because losing them is dangerous: with the wrong polarity a relay is on while
// the shutter rests, and "close" can switch both relays of a motor on together.
//
//  * The settings (ConfigStore) are the truth. This copy follows every save, and
//    is used when the settings are missing, damaged or rejected.
//  * A factory reset erases the settings and keeps this copy.
//  * With neither, nobody knows how the board is wired: the relays stay untouched
//    until the wiring was confirmed ("wiring confirm" on the serial console, or
//    a settings change that names the pins and polarity of every relay).

#include <Arduino.h>

#include "Config.h"

namespace sc {

class WiringStore {
 public:
  // Copies the stored wiring into cfg. False (cfg unchanged) without a valid copy.
  static bool load(AppConfig& cfg);
  // Writes only when something changed.
  static bool save(const AppConfig& cfg);
  // Copies pins and polarity (nothing else) from one configuration to another.
  static void copy(const AppConfig& from, AppConfig& to);
};

}  // namespace sc
