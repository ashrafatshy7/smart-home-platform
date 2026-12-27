#include "App.h"

#include <Arduino.h>
#if ARDUINO_USB_CDC_ON_BOOT
#include <hal/usb_serial_jtag_ll.h>
#endif

#include <memory>
#include <new>

#include "../core/Log.h"
#include "../core/NvsMigration.h"
#include "../core/System.h"
#include "../core/Tasks.h"
#include "../core/Version.h"

namespace sc {
namespace {
constexpr const char* kTag = "app";
constexpr uint32_t kSerialWaitMs = 1500;  // time for the USB serial monitor to attach
constexpr uint32_t kRestartDelayMs = 1500;
#if ARDUINO_USB_CDC_ON_BOOT
constexpr size_t kSerialBuffer = 8192;  // the longest answer, "log", is 6 KB
#endif
}  // namespace

MqttService* App::homeAssistant() {
#if SC_HOME_ASSISTANT
  return &mqtt_;
#else
  return nullptr;
#endif
}

void App::setup() {
  vTaskPrioritySet(nullptr, kMainLoopPriority);  // setup() and loop() run in the same task

  // First of all: every relay off. Until then the pins float, and a relay module
  // may switch on. (The log keeps these lines until the serial port is there.)
  // On the first boot with the 3.x partition table the settings, the identity, the
  // positions and the paired apps are copied from the old NVS area before that.
  NvsMigration::run();
  store_.load(config_);
  hardwareOk_ &= Device::beginAll(Device::Context{&config_, &store_});
  shutters_.begin(config_, store_);

#if ARDUINO_USB_CDC_ON_BOOT
  // The log must never hold up the relays and the buttons: with a computer that is
  // connected but does not read, one line could wait 2 s. Lines are dropped instead.
  Serial.setTxBufferSize(kSerialBuffer);
  Serial.setTxTimeoutMs(0);
#endif
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  // Bytes that came in before begin() are still in the hardware, but begin() cleared
  // their interrupt: nobody reads them, and the port would take no input any more, not
  // even after a reset. Throw them away; the next ones raise the interrupt again.
  {
    uint8_t old[64];
    noInterrupts();
    usb_serial_jtag_ll_read_rxfifo(old, sizeof(old));
    interrupts();
  }
#endif
  const uint32_t start = millis();
  while (!Serial && millis() - start < kSerialWaitMs) delay(10);
  {
    String early;
    Log::history(early);
    Serial.print(early);
  }
  Log::begin(Serial);
  SC_LOGI(kTag, "%s %s %s (%s)", kFirmwareName, kFirmwareVersion, kBuildName, kBuildDate);

  Log::setLevel(static_cast<LogLevel>(config_.device.logLevel));

  led_.begin(config_.led.pin, config_.led.brightness);
  led_.setMode(LedMode::Boot, millis());

  // Buttons and the receiver before the network: local control works whatever it does.
  hardwareOk_ &= rx_.begin(config_.rf, &shutters_);
  hardwareOk_ &= buttons_.begin(config_, shutters_);

  WifiService::startRadio(config_.device.hostname);  // MAC + true random numbers for the identity
  if (!identity_.begin()) SC_LOGE(kTag, "Device identity could not be loaded or created");
  clients_.load();
  bridge_.begin();
  web_.begin(WebUi::Context{&config_, &store_, &wifi_, homeAssistant()});
  server_.begin(bridge_, api_, web_);

  wifi_.begin(config_, store_, identity_, server_.handlePtr());
  // The main loop stands still during an upload.
  wifi_.setUpdateHooks([] { Device::haltAll("firmware update"); }, [] { Device::releaseAll(); });

  sync_.begin(config_, identity_.deviceId());
  cloud_.begin(CloudLink::Context{&config_, &identity_, &sync_});
  sync_.addLink(cloud_.mqtt(), cloud_.baseTopic());
#if SC_HOME_ASSISTANT
  if (config_.mqtt.host[0]) {
    char uri[96], will[96];
    snprintf(uri, sizeof(uri), "mqtt://%s:%u", config_.mqtt.host, config_.mqtt.port);
    snprintf(will, sizeof(will), "%s/status", config_.mqtt.baseTopic);
    mqtt_.begin(MqttService::Broker{uri, config_.device.hostname, config_.mqtt.user, config_.mqtt.password, will,
                                    config_.mqtt.keepaliveS});
  }
  sync_.addLink(mqtt_, config_.mqtt.baseTopic);
  ha_.begin(config_, store_, mqtt_, shutters_, wifi_, rx_, [this](JsonVariantConst p) {
    String errors;
    bool restarting = false;
    if (!applyPatch(p, errors, restarting)) ha_.settingsRejected();
  });
  ha_.setDuplicateCheck([this](const char* id, uint32_t now) { return sync_.duplicate(id, now); });
#endif
  api_.begin(LocalApi::Context{&config_, &store_, &shutters_, &wifi_, homeAssistant(), &identity_, &clients_, &led_,
                               &sync_, &cloud_,
                               [this](JsonVariantConst p, String& errors, bool& restarting) {
                                 return applyPatch(p, errors, restarting);
                               }},
             server_);
  console_.begin(Serial, SerialConsole::Context{&config_, &store_, &shutters_, &rx_, &wifi_, homeAssistant(),
                                                &identity_, &clients_, &sync_, &cloud_,
                                                [this](JsonVariantConst p, String& errors, bool& restarting) {
                                                  return applyPatch(p, errors, restarting);
                                                }});

  SC_LOGI(kTag, "Device %s, %u paired app(s)", identity_.deviceId(), clients_.count());
  if (!hardwareOk_) SC_LOGE(kTag, "Some hardware could not be started: check the settings");
  SC_LOGI(kTag, "Ready. Type 'help' for serial commands.");
}

void App::loop() {
  const uint32_t now = millis();

  rx_.loop();
  buttons_.loop(now, wifi_.fsm().canCancel());
  shutters_.loop(now);
  Device::loopAll(now);
  handleGesture();
  bridge_.poll();  // HTTP / WebSocket requests, answered here (single-task state)
  wifi_.loop(now);
  if (wifi_.takeConnectedEvent()) led_.showSuccess(now);
  const bool online = wifi_.connected() && !wifi_.settingUp();
  if (online && !wasOnline_) {
    cloud_.mqtt().start();
    if (MqttService* ha = homeAssistant()) ha->start();
  }
  wasOnline_ = online;
  server_.setApActive(wifi_.apActive());
  cloud_.loop(now, online);  // commands; reconnection with backoff + jitter
#if SC_HOME_ASSISTANT
  mqtt_.loop(now, online);
  ha_.loop(now);
#endif
  sync_.loop(now);
  web_.loop(now);
  api_.loop(now);
  console_.loop();

  if (buttons_.takeFactoryResetRequest()) System::scheduleFactoryReset("reset button held");
  updateLed(now);
  if (System::restartDue(now)) restart();

  watchPace(now);
  delay(1);  // let the idle task run (task watchdog)
}

// Says when the relays and buttons had to wait: inside a pass (something blocked
// it) or between two passes (other tasks kept the processor).
void App::watchPace(uint32_t passStartMs) {
  constexpr uint32_t kSlowMs = 200;
  const uint32_t end = millis();
  const uint32_t inside = end - passStartMs;
  const uint32_t between = lastPassEndMs_ ? passStartMs - lastPassEndMs_ : 0;
  lastPassEndMs_ = end;
  if (inside > kSlowMs) SC_LOGW(kTag, "The main loop was blocked for %lu ms", static_cast<unsigned long>(inside));
  if (between > kSlowMs) SC_LOGW(kTag, "The main loop waited %lu ms for the processor", static_cast<unsigned long>(between));
}

void App::handleGesture() {
  // Wi-Fi reset only: calibration, travel times, remotes, the identity and the
  // paired apps are kept. The previous network stays saved until a new one works.
  switch (buttons_.takeGestureEvent()) {
    case StopGesture::Event::StartSmartConfig:
      wifi_.requestProvisioning(ProvMode::SmartConfig);
      break;
    case StopGesture::Event::StartSoftAp:
      wifi_.requestProvisioning(ProvMode::SoftAp);
      break;
    case StopGesture::Event::Cancel:
      wifi_.cancelProvisioning();
      break;
    default:
      break;
  }
}

void App::updateLed(uint32_t nowMs) {
  if (rx_.revision() != lastRfRevision_) {
    lastRfRevision_ = rx_.revision();
    led_.flash(0, 255, 255, 150);
  }
  const ProvisioningFsm& fsm = wifi_.fsm();
  LedMode mode;
  if (buttons_.gestureReady()) mode = LedMode::SmartConfigReady;
  else if (fsm.state() == ProvState::SmartConfig) mode = LedMode::SmartConfig;
  else if (fsm.state() == ProvState::SoftAp) mode = LedMode::SoftAp;
  else if (!hardwareOk_ || (!store_.lastLoadOk() && store_.loadMessages().length())) mode = LedMode::Error;
  else if (fsm.state() == ProvState::Error) mode = LedMode::Error;
  else if (fsm.state() == ProvState::Unconfigured) mode = LedMode::Unconfigured;
  else if (fsm.state() == ProvState::WifiConnecting) mode = LedMode::Connecting;
  else if (fsm.state() == ProvState::Reconnecting) mode = fsm.attemptRunning() ? LedMode::Connecting : LedMode::ConnectionError;
  else if (cloud_.joined() && !cloud_.mqtt().connected()) mode = LedMode::MqttDown;
  else if (const MqttService* ha = homeAssistant(); ha && ha->configured() && !ha->connected()) mode = LedMode::MqttDown;
  else mode = LedMode::Off;
  led_.setMode(mode, nowMs);
  led_.loop(nowMs);
}

bool App::applyPatch(JsonVariantConst patch, String& errors, bool& restarting) {
  // On the heap: the stack of the main loop is small.
  const std::unique_ptr<const AppConfig> before(new (std::nothrow) AppConfig(config_));
  if (!before) {
    errors = "out of memory";
    return false;
  }
  const DeviceMask wiringKnown = store_.wiringKnownMask();
  String warnings;
  restarting = false;
  if (!store_.applyPatch(config_, patch, errors, warnings)) {
    SC_LOGW(kTag, "Setting not applied:\n%s", errors.c_str());
    return false;
  }
  if (warnings.length()) SC_LOGD(kTag, "Settings warnings:\n%s", warnings.c_str());
  if (ConfigStore::restartNeeded(*before, config_) || store_.wiringKnownMask() != wiringKnown) {
    restarting = true;
    System::scheduleRestart(kRestartDelayMs, "settings changed");
    return true;
  }
  Log::setLevel(static_cast<LogLevel>(config_.device.logLevel));
  led_.setBrightness(config_.led.brightness);
  buttons_.setTiming(config_.buttons);
  shutters_.applyTiming();
  wifi_.applySettings();
  SC_LOGI(kTag, "Settings applied");
  return true;
}

void App::restart() {
  Device::haltAll("restart");  // stops, saves the positions and blocks new movements
  if (System::factoryResetPending()) {
    SC_LOGW(kTag, "Factory reset: erasing settings, positions, paired apps and the cloud login (the device identity stays)");
    Device::eraseAllSaved();
    store_.erase();
    clients_.clear();
    cloud_.erase();
  }
  SC_LOGW(kTag, "Restarting (%s)", System::restartReason());
  Serial.flush();
  delay(100);
  ESP.restart();
}

}  // namespace sc
