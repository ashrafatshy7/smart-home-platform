#pragma once
// Line-based commands on the USB serial port (115200 baud). Type "help".
// Everything that can be set in Home Assistant can be set here too, which helps
// when the controller is not on the network yet.

#include <Arduino.h>
#include <ArduinoJson.h>

#include <functional>

#include "../config/Config.h"

namespace sc {

class ConfigStore;
#if SC_SHUTTERS
class ShutterController;
#endif
#if SC_REMOTES
class RemoteControl;
class RfReceiver;
#endif
class WifiService;
class MqttService;
class DeviceIdentity;
class ClientRegistry;
class SyncManager;
class CloudLink;

class SerialConsole {
 public:
  struct Context {
    AppConfig* cfg;
    ConfigStore* store;
#if SC_SHUTTERS
    ShutterController* shutters;
#endif
#if SC_REMOTES
    RemoteControl* remotes;
    RfReceiver* rx;
#endif
    WifiService* wifi;
    MqttService* mqtt;  // Home Assistant, nullptr in the production build
    DeviceIdentity* identity;
    ClientRegistry* clients;
    SyncManager* sync;
    CloudLink* cloud;
    // Same path as the app and Home Assistant: applied at once where possible.
    std::function<bool(JsonVariantConst patch, String& errors, bool& restarting)> applyPatch;
  };

  void begin(Stream& io, const Context& ctx);
  void loop();

 private:
  void execute(char* line);
  void help();
  void status();
#if SC_REMOTES
  void rf();
#endif
  void pins();
  void printConfig();
  void pairing();
  void cloud(const char* token);
  void provision(const char* arg);
  void clients(const char* arg);
  void applyPatch(const char* json);
#if SC_SHUTTERS
  bool parseShutter(const char* arg, uint8_t& index);
#endif

  Stream* io_ = nullptr;
  Context ctx_{};
  char line_[512] = {};
  size_t len_ = 0;
  bool overflow_ = false;
};

}  // namespace sc
