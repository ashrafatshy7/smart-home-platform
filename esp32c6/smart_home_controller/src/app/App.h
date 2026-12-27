#pragma once
// Creates every module from the configuration and runs them, together with the devices
// that the sketch constructed (Device.h).

#include "../config/Config.h"
#include "../cloud/CloudLink.h"
#include "../config/ConfigStore.h"
#include "../core/Build.h"
#include "../core/MainBridge.h"
#include "../identity/ClientRegistry.h"
#include "../identity/DeviceIdentity.h"
#include "../input/ButtonManager.h"
#if SC_HOME_ASSISTANT
#include "../net/HaBridge.h"
#endif
#include "../net/LocalApi.h"
#include "../net/LocalServer.h"
#include "../net/MqttService.h"
#include "../net/WebUi.h"
#include "../net/WifiService.h"
#include "../rf/RemoteControl.h"
#include "../rf/RfReceiver.h"
#include "../shutter/ShutterController.h"
#include "../sync/SyncManager.h"
#include "../ui/SerialConsole.h"
#include "../ui/StatusLed.h"

namespace sc {

class App {
 public:
  void setup();
  void loop();

 private:
  void updateLed(uint32_t nowMs);
  void handleGesture();
  void watchPace(uint32_t nowMs);
  MqttService* homeAssistant();  // nullptr in the production build
  // A settings patch (Home Assistant or the app): applied live, or saved and
  // restarted. False with `errors` when it was rejected.
  bool applyPatch(JsonVariantConst patch, String& errors, bool& restarting);
  void restart();

  AppConfig config_{};
  ConfigStore store_;
#if SC_SHUTTERS
  ShutterController shutters_;
#endif
#if SC_REMOTES
  RfReceiver rx_;
  RemoteControl remotes_;
  uint32_t lastRfRevision_ = 0;
#endif
  ButtonManager buttons_;
  DeviceIdentity identity_;
  ClientRegistry clients_;
  MainBridge bridge_;
  LocalServer server_;
  LocalApi api_;
  WifiService wifi_;
  CloudLink cloud_;
#if SC_HOME_ASSISTANT
  MqttService mqtt_;  // to the Home Assistant broker
  HaBridge ha_;
#endif
  WebUi web_;
  SerialConsole console_;
  StatusLed led_;
  SyncManager sync_;

  bool hardwareOk_ = true;
  bool wasOnline_ = false;
  uint32_t lastPassEndMs_ = 0;
};

}  // namespace sc
