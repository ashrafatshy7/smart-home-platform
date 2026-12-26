#pragma once
// Owns the shutters and their relays, routes commands from every source,
// maps remote codes to shutters, runs the "learn a remote button" procedure and
// keeps the positions in flash across restarts.
//
// Every source (buttons, remote, app, cloud, Home Assistant, serial) goes through
// command(), so the rules hold for all of them:
//  * STOP always works. While a STOP button is held (or UP and DOWN together), that
//    shutter does not start, whoever asks.
//  * The saved position is removed when a movement starts and written after it. After a
//    power cut in between there is none: the position is unknown (see Shutter.h).

#include <Arduino.h>
#include <Preferences.h>

#include "../config/Config.h"
#include "../config/ConfigStore.h"
#include "../rf/RfReceiver.h"
#include "RelayMotorDriver.h"
#include "Shutter.h"

namespace sc {

class ShutterController : public RfCodeListener {
 public:
  struct LearnStatus {
    bool active;
    uint8_t shutter;
    MotorCommand button;
    char message[128];
  };

  bool begin(AppConfig& cfg, ConfigStore& store);
  void loop(uint32_t nowMs);

  static constexpr uint8_t count() { return kShutterCount; }
  const Shutter& shutter(uint8_t i) const { return shutters_[i]; }
  const RelayMotorDriver& relays(uint8_t i) const { return relays_[i]; }

  // index may be kAllShutters; `except` skips one shutter (long press "all").
  bool command(uint8_t index, ShutterAction action, float position, CommandSource source,
               uint8_t except = kAllShutters);
  void calibrate(uint8_t index, float position);
  // The shutter's own buttons keep it from moving (STOP held, or UP + DOWN). Stops it
  // when that begins, and returns true for that call only.
  bool setHeld(uint8_t index, bool held);
  // Counts every STOP of this shutter, whatever its source.
  uint32_t stopCount(uint8_t index) const { return index < kShutterCount ? stops_[index] : 0; }
  // Before a restart or a firmware upload: stops everything, saves the positions
  // and accepts no movement until release().
  void halt(const char* why);
  void release() { halted_ = false; }
  // Where the last accepted command for this shutter came from (for the state sync).
  CommandSource lastSource(uint8_t index) const { return index < kShutterCount ? lastSource_[index] : CommandSource::Internal; }

  void onRfCode(const RfEvent& e) override;
  // Which shutter / button a received code belongs to. Returns false for unknown codes.
  bool identify(uint64_t code, uint8_t& shutter, MotorCommand& button, bool& isRelease) const;

  bool startLearn(uint8_t shutter, MotorCommand button, uint32_t nowMs);
  void cancelLearn();
  const LearnStatus& learnStatus() const { return learn_; }
  uint32_t learnRevision() const { return learnRevision_; }  // changes with every learn message

  // Applies changed travel times and relay timing (other settings are read live).
  void applyTiming();

  void erasePositions();

 private:
  enum class LearnStage : uint8_t { Idle, WaitPress, WaitRelease };

  void learnCode(uint64_t code, uint32_t nowMs);
  bool storeLearned(int16_t release);
  bool stopByRemote(uint32_t id, uint16_t channel, int16_t cmd);
  bool isStopCode(uint32_t id, uint16_t channel, uint8_t command) const;
  void finishLearn(const char* message);
  void forgetSaved(uint8_t i);
  void persist(uint8_t i);
  void setLearnMessage(const char* message);
  uint32_t relayMaxOnMs(const ShutterConfig& sc) const;

  AppConfig* cfg_ = nullptr;
  ConfigStore* store_ = nullptr;
  Shutter shutters_[kShutterCount];
  RelayMotorDriver relays_[kShutterCount];
  bool relaysOk_[kShutterCount] = {};
  bool unsaved_[kShutterCount] = {};  // the flash holds no position: write it after the movement
  uint32_t saveRetryAtMs_[kShutterCount] = {};
  bool held_[kShutterCount] = {};
  uint32_t stops_[kShutterCount] = {};
  bool halted_ = false;
  CommandSource lastSource_[kShutterCount] = {};
  Preferences prefs_;
  bool prefsOk_ = false;

  LearnStatus learn_{};
  uint32_t learnRevision_ = 0;
  LearnStage learnStage_ = LearnStage::Idle;
  uint32_t learnDeadlineMs_ = 0;
  uint32_t learnRemoteId_ = 0;
  uint16_t learnChannel_ = 0;
  uint8_t learnPress_ = 0;
};

}  // namespace sc
