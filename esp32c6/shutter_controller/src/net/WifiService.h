#pragma once
#include <string.h>
// Wi-Fi: station, provisioning and reconnection, driven by ProvisioningFsm.
//
//  * Station: joins the saved network. When it drops, it retries with
//    exponential backoff (wifi.connect_timeout_s per attempt, at most
//    wifi.ap_retry_s between attempts). It never opens a provisioning mode by
//    itself when a network is saved, and the shutters keep working offline.
//  * EZ mode: Espressif SmartConfig, ESPTouch V2, AES-encrypted with the
//    device's own key. The received network is joined first; only once it has
//    an IP address is it saved (and the ESPTouch ack goes back to the phone).
//  * AP mode: Espressif network provisioning (SoftAP scheme, Security 2 =
//    SRP6a with the device's PoP) on a WPA2 access point "SmartHome-C6-XXXX"
//    with the device's own password. The protocomm endpoints share the local
//    HTTP server (port 80). Wrong passwords can be retried; the AP closes after
//    success or provisioning.softap_timeout_s.
//  * mDNS (<hostname>.local, service _smarthome._tcp) and ArduinoOTA once the
//    station has an IP.
//
// Driver and provisioning callbacks run in other tasks: they only queue events,
// which loop() feeds to the state machine.

#include <Arduino.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <functional>

#include "../config/Config.h"
#include "ProvisioningFsm.h"

namespace sc {

class ConfigStore;
class DeviceIdentity;

class WifiService : public ProvisioningPort {
 public:
  void begin(AppConfig& cfg, ConfigStore& store, DeviceIdentity& identity, void* httpdHandlePtr);
  // Starts the Wi-Fi driver only (needed before DeviceIdentity::begin for the MAC and RNG).
  static void startRadio(const char* hostname);
  void loop(uint32_t nowMs);
  void applySettings();  // provisioning / timing settings changed
  // Firmware upload over the network: `start` before anything is written, `failed`
  // when it did not work (after a good one the controller restarts).
  void setUpdateHooks(std::function<void()> start, std::function<void()> failed) {
    updateStart_ = std::move(start);
    updateFailed_ = std::move(failed);
  }

  // Requests from the gesture, the app, Home Assistant or the serial console.
  void requestProvisioning(ProvMode mode) { fsm_.request(mode, millis()); }
  void cancelProvisioning() { fsm_.cancelProvisioning(millis()); }
  void openPairingWindow() { fsm_.openPairingWindow(millis()); }
  void onClaimed() { fsm_.onClaimed(millis()); }
  // AP mode setup page: join this network (saved only once it got an IP).
  // False when AP mode is not waiting for a network or the values are not valid.
  bool tryCredentials(const char* ssid, const char* password);

  bool connected() const { return WiFi.status() == WL_CONNECTED; }
  bool apActive() const { return softApActive_; }
  bool pairingOpen() const { return fsm_.pairingOpen(); }
  const ProvisioningFsm& fsm() const { return fsm_; }
  // A phone is setting this device up, or did so moments ago and now pairs with it
  // and adds it to an account. Other connections wait until that is done.
  bool settingUp() const { return quietUntilMs_ != 0; }
  // True once after every new connection (the IP is ready).
  bool takeConnectedEvent();
  IPAddress ip() const { return WiFi.localIP(); }
  IPAddress apIp() const { return WiFi.softAPIP(); }
  int8_t rssi() const { return connected() ? WiFi.RSSI() : 0; }
  const char* stateName() const;
  // Hex of the app's EZ-mode session id (ESPTouch reserved data), "" if none.
  // The app's 16 random EZ-mode bytes (hex), until the next EZ mode or a claim with them.
  const char* provisioningSession() const { return provSession_; }
  void clearProvisioningSession() { memset(provSession_, 0, sizeof(provSession_)); }

  // ProvisioningPort
  bool hasSavedCredentials() const override { return cfg_->wifi.ssid[0] != '\0'; }
  void connectSaved() override;
  void disconnectStation() override;
  bool startSmartConfig() override;
  void stopSmartConfig() override;
  bool startSoftAp() override;
  void stopSoftAp() override;
  bool closing() const override { return stopping_; }
  bool linked() const override { return connected(); }
  bool commitPending() override;
  void discardPending() override;
  uint32_t random32() override;

 private:
  enum class Ev : uint8_t {
    GotIp,
    Disconnected,
    ScCredentials,
    ScAckDone,
    ProvCredRecv,
    ProvCredFail,
    ProvCredSuccess,
    ProvStopped,
  };
  struct Event {
    Ev type;
    uint8_t reason;
    char ssid[33];
    char password[65];
    char session[33];
    int16_t rvdLen;  // EZ mode: reserved-data bytes received (-1: could not be read)
  };

  static void onProvEvent(void* arg, esp_event_base_t base, int32_t id, void* data);
  // EZ mode credentials and the app's session bytes (reserved data).
  static void onScEvent(void* arg, esp_event_base_t base, int32_t id, void* data);
  void push(const Event& e);
  void handle(const Event& e, uint32_t nowMs);
  void startServices();
  bool listenForApp();  // EZ mode: leaves the network and starts SmartConfig
  void releaseProvEndpoints();
  ProvisioningFsm::Settings fsmSettings() const;
  static LinkFailure classify(uint8_t reason);
  static bool validCredentials(const char* ssid, const char* password);

  AppConfig* cfg_ = nullptr;
  ConfigStore* store_ = nullptr;
  DeviceIdentity* identity_ = nullptr;
  void* httpd_ = nullptr;
  QueueHandle_t events_ = nullptr;
  ProvisioningFsm fsm_;

  uint32_t quietUntilMs_ = 0;  // settingUp(), 0 = not
  bool smartConfigActive_ = false;
  bool softApActive_ = false;
  bool provInitDone_ = false;
  volatile bool stopping_ = false;
  uint32_t stopStartMs_ = 0;
  bool connectAfterStop_ = false;
  bool connectedEvent_ = false;
  bool wasConnected_ = false;
  bool servicesStarted_ = false;
  char provSession_[33] = {};

  std::function<void()> updateStart_, updateFailed_;

  bool unsavedNetwork_ = false;  // in use (config in RAM), but writing it to flash failed
  bool manualTry_ = false;  // a setup-page attempt is running
  bool pendingValid_ = false;
  char pendingSsid_[33] = {};
  char pendingPassword_[65] = {};
};

}  // namespace sc
