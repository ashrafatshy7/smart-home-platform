#pragma once
// The original remotes of the shutters: which received code belongs to which shutter and
// button, and learning a remote button. The commands go through the ShutterController.

#include "../core/Types.h"
#if SC_REMOTES

#include <Arduino.h>

#include "../config/Config.h"
#include "../config/ConfigStore.h"
#include "../shutter/ShutterController.h"
#include "RfReceiver.h"

namespace sc {

class RemoteControl : public RfCodeListener {
 public:
  struct LearnStatus {
    bool active;
    uint8_t shutter;
    MotorCommand button;
    char message[128];
  };

  void begin(AppConfig& cfg, ConfigStore& store, ShutterController& shutters);
  void loop(uint32_t nowMs);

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
  ShutterController* shutters_ = nullptr;

  LearnStatus learn_{};
  uint32_t learnRevision_ = 0;
  LearnStage learnStage_ = LearnStage::Idle;
  uint32_t learnDeadlineMs_ = 0;
  uint32_t learnRemoteId_ = 0;
  uint16_t learnChannel_ = 0;
  uint8_t learnPress_ = 0;
};

}  // namespace sc

#endif  // SC_REMOTES
