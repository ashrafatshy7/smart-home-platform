#pragma once
// A shutter: the motor behind two relays and its three push buttons. One line in
// smart_home_controller.ino makes one:
//
//   Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});   // up, down; up, stop, down
//   Shutter shutter2(2, Relays{10, 11});                      // without buttons
//
// Its name, travel times and remote are settings: the user chooses them in the app.
//
// Every command goes through command(), whatever its source, so the rules hold for
// all of them:
//  * STOP always works. While its STOP button is held (or UP and DOWN together) the
//    shutter does not start, whoever asks.
//  * The saved position is removed when a movement starts and written after it. After a
//    power cut in between there is none: the position is unknown (see ShutterModel.h).

#include "../core/Types.h"
#if SC_SHUTTERS

#include <Arduino.h>
#include <Preferences.h>

#include "../config/Config.h"
#include "../device/Device.h"
#include "RelayMotorDriver.h"
#include "ShutterModel.h"

namespace sc {

class Shutter : public Device {
 public:
  Shutter(uint8_t number, Relays relays, Buttons buttons = Buttons{kNoPin, kNoPin, kNoPin})
      : Device(number), codeRelays_(relays), codeButtons_(buttons) {}

  // The shutter with the number index + 1, or nullptr.
  static Shutter* at(int index);
  // Removes the saved positions of shutters that do not exist any more: such a position
  // would be wrong when the shutter comes back.
  static void forgetRemoved();

  Capability capability() const override { return Capability::Cover; }
  void addDefaults(AppConfig& cfg) const override;
  bool begin(const Context& ctx) override;
  void loop(uint32_t nowMs) override;
  void state(ChannelState& out) const override;
  bool command(DeviceAction action, float position, CommandSource source) override;
  void halt(const char* why) override;
  void release() override { halted_ = false; }
  void eraseSaved() override;

  const ShutterModel& model() const { return model_; }
  const RelayMotorDriver& relays() const { return relays_; }
  const ShutterConfig& config() const { return *cfg_; }

  void calibrate(float position);
  // Its own buttons keep it from moving (STOP held, or UP + DOWN). Stops it when that
  // begins, and returns true for that call only.
  bool setHeld(bool held);
  // Counts every STOP, whatever its source.
  uint32_t stopCount() const { return stops_; }
  // Applies changed travel times and relay timing (other settings are read live).
  void applyTiming();

 private:
  uint32_t relayMaxOnMs() const;
  void forgetSaved();
  void persist();

  const Relays codeRelays_;
  const Buttons codeButtons_;
  const ShutterConfig* cfg_ = nullptr;
  ShutterModel model_;
  RelayMotorDriver relays_;
  Preferences prefs_;
  bool prefsOk_ = false;
  bool relaysOk_ = false;
  bool unsaved_ = false;  // the flash holds no position: write it after the movement
  uint32_t saveRetryAtMs_ = 0;
  bool held_ = false;
  bool halted_ = false;
  uint32_t stops_ = 0;
  CommandSource lastSource_ = CommandSource::Internal;
};

}  // namespace sc

#endif  // SC_SHUTTERS
