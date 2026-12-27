#pragma once
// What concerns more than one shutter: commands for all of them, the original remotes
// (which code belongs to which shutter) and learning a remote button. The shutters
// themselves are devices with their own rules, see Shutter.h.

#include <Arduino.h>

#include "../config/Config.h"
#include "../config/ConfigStore.h"
#include "../rf/RfReceiver.h"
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

  void begin(AppConfig& cfg, ConfigStore& store);
  void loop(uint32_t nowMs);

  // index may be kAllShutters; `except` skips one shutter (long press "all"). False when
  // it was refused, or there is no such shutter.
  bool command(uint8_t index, DeviceAction action, float position, CommandSource source,
               uint8_t except = kAllShutters);
  void applyTiming();

  void onRfCode(const RfEvent& e) override;
  // Which shutter / button a received code belongs to. Returns false for unknown codes.
  bool identify(uint64_t code, uint8_t& shutter, MotorCommand& button, bool& isRelease) const;

  bool startLearn(uint8_t shutter, MotorCommand button, uint32_t nowMs);
  void cancelLearn();
  const LearnStatus& learnStatus() const { return learn_; }
  uint32_t learnRevision() const { return learnRevision_; }  // changes with every learn message

 private:
  enum class LearnStage : uint8_t { Idle, WaitPress, WaitRelease };

  void learnCode(uint64_t code, uint32_t nowMs);
  bool storeLearned(int16_t release);
  bool stopByRemote(uint32_t id, uint16_t channel, int16_t cmd);
  bool isStopCode(uint32_t id, uint16_t channel, uint8_t command) const;
  void finishLearn(const char* message);
  void setLearnMessage(const char* message);

  AppConfig* cfg_ = nullptr;
  ConfigStore* store_ = nullptr;

  LearnStatus learn_{};
  uint32_t learnRevision_ = 0;
  LearnStage learnStage_ = LearnStage::Idle;
  uint32_t learnDeadlineMs_ = 0;
  uint32_t learnRemoteId_ = 0;
  uint16_t learnChannel_ = 0;
  uint8_t learnPress_ = 0;
};

}  // namespace sc
