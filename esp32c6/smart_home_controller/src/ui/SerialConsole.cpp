#include "SerialConsole.h"

#include "../sync/SyncManager.h"

#include <ArduinoJson.h>
#include <strings.h>

#include "../cloud/CloudLink.h"
#include "../cloud/CloudServer.h"
#include "../config/ConfigStore.h"
#include "../core/Build.h"
#include "../core/Hex.h"
#include "../core/Log.h"
#include "../core/System.h"
#include "../core/Version.h"
#include "../identity/ClientRegistry.h"
#include "../identity/DeviceIdentity.h"
#include "../input/Pairing.h"
#include "../light/Light.h"
#include "../net/MqttService.h"
#include "../net/WifiService.h"
#include "../rf/RemoteControl.h"
#include "../rf/RfReceiver.h"
#include "../shutter/ShutterController.h"

namespace sc {
void SerialConsole::begin(Stream& io, const Context& ctx) {
  io_ = &io;
  ctx_ = ctx;
}

void SerialConsole::loop() {
  while (io_->available()) {
    const int c = io_->read();
    if (c == '\r') continue;
    if (c == '\n') {
      line_[len_] = '\0';
      if (overflow_) io_->println("Line too long, ignored");
      else if (len_) execute(line_);
      len_ = 0;
      overflow_ = false;
    } else if (len_ < sizeof(line_) - 1) {
      line_[len_++] = static_cast<char>(c);
    } else {
      overflow_ = true;
    }
  }
}

void SerialConsole::help() {
  io_->print(
#if SC_SHUTTERS
      "Commands (n = number of the device; for shutters also 'all'):\n"
      "  open <n> | close <n> | stop <n>   move a shutter\n"
      "  pos <n> <0-100>                   go to a position\n"
      "  calibrate <n> <0-100>             set the estimated position\n"
#else
      "Commands (n = number of the device):\n"
#endif
#if SC_LIGHTS
      "  on <n> | off <n>                  switch a light\n"
#endif
#if SC_REMOTES
      "  learn <n> <up|stop|down>          learn a remote button; 'learn cancel'\n"
      "  rf                                show the receiver and its codes\n"
#endif
      "  status | log                      show state, recent log\n"
      "  pins                              the pins: set level vs. real level\n"
      "  config                            print the configuration (JSON)\n"
      "  set <json>                        merge JSON into the configuration\n"
      "                                    e.g. set {\"led\":{\"brightness\":20}}\n"
      "  wifi <ssid> [password]            set the Wi-Fi network\n"
#if SC_HOME_ASSISTANT
      "  mqtt <host> [port] [user] [pass]  set the Home Assistant broker\n"
#endif
      "  cloud                             server, account and the line for the factory list\n"
#if !SC_PRODUCTION
      "  cloud <token>                     join an account without the app (server: npm run try)\n"
#endif
      "  loglevel <debug|info|warn|error>  change the log level now (not saved)\n"
      "  pairing                           device ID, setup code and AP password (keep private)\n"
      "  provision <ez|ap|stop>            start EZ mode / AP mode, or stop and restore the saved network\n"
      "  clients [forget]                  apps paired with this controller; 'forget' removes them all\n"
      "  restart | factory-reset\n");
}

#if SC_SHUTTERS
bool SerialConsole::parseShutter(const char* arg, uint8_t& index) {
  if (!arg) return false;
  if (!strcasecmp(arg, "all")) {
    index = kAllShutters;
    return true;
  }
  char* end = nullptr;
  const long n = strtol(arg, &end, 10);
  if (end == arg || *end || n < 1 || n > kMaxDevices || !Shutter::at(static_cast<int>(n) - 1)) {
    io_->printf("No shutter %s (see 'status')\n", arg);
    return false;
  }
  index = static_cast<uint8_t>(n - 1);
  return true;
}
#endif

void SerialConsole::status() {
  io_->printf("%s %s, uptime %lu s, free heap %lu\n", kFirmwareName, kFirmwareVersion,
              static_cast<unsigned long>(millis() / 1000), static_cast<unsigned long>(ESP.getFreeHeap()));
  io_->printf("Wi-Fi: %s, IP %s, AP %s, RSSI %d | Home Assistant: %s\n", ctx_.wifi->stateName(), ctx_.wifi->ip().toString().c_str(),
              ctx_.wifi->apActive() ? ctx_.wifi->apIp().toString().c_str() : "off", ctx_.wifi->rssi(),
              ctx_.mqtt && ctx_.mqtt->configured() ? ctx_.mqtt->stateName() : "not used");
  const ProvisioningFsm& fsm = ctx_.wifi->fsm();
  io_->printf("Device %s | paired apps %u | pairing %s", ctx_.identity->deviceId(), ctx_.clients->count(),
              fsm.pairingOpen() ? "open" : "closed");
  if (const uint32_t left = fsm.remainingS(millis())) io_->printf(" | %lu s left", static_cast<unsigned long>(left));
  if (fsm.lastError()[0]) io_->printf(" | last error: %s", fsm.lastError());
  io_->println();
  if (ctx_.sync)
    io_->printf("Cloud: %s, %s | sync %s, state revision %llu\n", ctx_.cloud->stateName(),
                ctx_.cloud->mqtt().stateName(), toString(ctx_.sync->cloudSync()),
                static_cast<unsigned long long>(ctx_.sync->revision()));
  for (const Device* d = Device::first(); d; d = d->next()) {  // in the order of the sketch
#if SC_LIGHTS
    if (const Light* light = Light::at(d->index())) {
      io_->printf("  %u %-20s %s\n", d->number(), light->config().name, light->on() ? "on" : "off");
      continue;
    }
#endif
#if SC_SHUTTERS
    const Shutter* shutter = Shutter::at(d->index());
    const ShutterModel& s = shutter->model();
    char pos[16] = "unknown";
    if (s.positionKnown()) snprintf(pos, sizeof(pos), "%.1f %%", s.position());
    io_->printf("  %u %-20s %-8s %7s  (up %.1f s, down %.1f s)\n", d->number(), shutter->config().name, s.stateName(), pos,
                shutter->config().travelUpMs / 1000.0f, shutter->config().travelDownMs / 1000.0f);
#endif
  }
#if SC_REMOTES
  const RemoteControl::LearnStatus& l = ctx_.remotes->learnStatus();
  if (l.message[0]) io_->printf("Learn: %s\n", l.message);
#endif
}

// What the firmware sets on every pin next to what the pin really reads, to tell a
// wiring or relay-module fault from a firmware one. An output pin reads its own pad
// level (Arduino's OUTPUT mode keeps the input enabled).
void SerialConsole::pins() {
  auto level = [](int8_t pin) { return digitalRead(pin) == HIGH ? "HIGH" : "LOW "; };
  auto relay = [this](const char* device, const char* name, int8_t pin, bool on) {
    if (pin == kNoPin) return;
    const bool isHigh = digitalRead(pin) == HIGH;
    io_->printf("  %s %-4s relay  GPIO %2d  set %-3s -> should be %s, reads %s%s\n", device, name, pin, on ? "ON" : "OFF",
                on ? "HIGH" : "LOW ", isHigh ? "HIGH" : "LOW ",
                on == isHigh ? "" : "  <-- MISMATCH: pin held from outside (wiring / short)");
  };
  auto button = [this, level](const char* device, const char* name, int8_t pin) {
    if (pin == kNoPin) return;
    io_->printf("  %s %-4s button GPIO %2d  reads %s (%s)\n", device, name, pin, level(pin),
                digitalRead(pin) == LOW ? "pressed" : "released");
  };
  for (const Device* d = Device::first(); d; d = d->next()) {
#if SC_LIGHTS
    if (const Light* light = Light::at(d->index())) {
      const LightConfig& l = light->config();
      relay(l.name, "", l.relayPin, light->on());
      button(l.name, "", l.buttonPin);
      continue;
    }
#endif
#if SC_SHUTTERS
    const Shutter* shutter = Shutter::at(d->index());
    const ShutterConfig& s = shutter->config();
    const Direction on = shutter->relays().activeDirection();
    relay(s.name, "up", s.relay.upPin, on == Direction::Up);
    relay(s.name, "down", s.relay.downPin, on == Direction::Down);
    button(s.name, "up", s.buttons.up);
    button(s.name, "stop", s.buttons.stop);
    button(s.name, "down", s.buttons.down);
#endif
  }
  if (const Pairing* p = Pairing::inUse()) {
    for (int8_t pin : {p->button(), p->second()}) {
      if (pin == kNoPin) continue;
      io_->printf("  Pairing button        GPIO %2d  reads %s (%s)\n", pin, level(pin),
                  digitalRead(pin) == LOW ? "pressed" : "released");
    }
  }
#if SC_REMOTES
  if (ctx_.cfg->rf.rxPin != kNoPin)
    io_->printf("  RF receiver DATA      GPIO %2d  reads %s\n", ctx_.cfg->rf.rxPin, level(ctx_.cfg->rf.rxPin));
#endif
}

#if SC_REMOTES
void SerialConsole::rf() {
  if (!ctx_.rx->enabled()) {
    io_->println("Receiver: not configured (rf.rx_pin)");
  } else {
    const RfReceiver::Stats st = ctx_.rx->stats();
    io_->printf("Receiver GPIO %d: %lu edges/s, %lu frames, %lu valid, %lu codes, %lu overflows\n", st.pin,
                static_cast<unsigned long>(st.edgesPerSec), static_cast<unsigned long>(st.decoder.frames),
                static_cast<unsigned long>(st.decoder.verified), static_cast<unsigned long>(st.decoder.codes),
                static_cast<unsigned long>(st.overflows));
  }
  const uint32_t now = millis();
  for (uint8_t i = 0; i < ctx_.rx->recentCount(); ++i) {
    const RfEvent& e = ctx_.rx->recent(i);
    char hex[17];
    toHex(e.code, 16, hex);
    uint8_t shutter;
    MotorCommand button;
    bool release;
    io_->printf("  %5lus ago  %s", static_cast<unsigned long>((now - e.atMs) / 1000), hex);
    if (ctx_.remotes->identify(e.code, shutter, button, release))
      io_->printf("  %s %s%s", ctx_.cfg->shutters[shutter].name, toString(button), release ? " (release)" : "");
    io_->println();
  }
}
#endif

// The setup code is printed only on request, straight to the console and never
// to the log buffer.
void SerialConsole::pairing() {
  const DeviceIdentity& id = *ctx_.identity;
  char code[kSetupCodeLen + 4];
  formatSetupCode(id.setupCode(), code);
  // Same rule as WifiService::startSoftAp: an override of 8+ characters wins.
  const char* apPass = strlen(ctx_.cfg->wifi.apPassword) >= 8 ? ctx_.cfg->wifi.apPassword : id.secrets().apPassword;
  io_->printf("Device ID:   %s\nType:        %s\nSetup code:  %s\nAP network:  %s\nAP password: %s\n",
              id.deviceId(), kDeviceType, code, id.apSsid(), apPass);
  io_->println("Keep the setup code and AP password private: they prove ownership. Type the device ID and setup code in the app.");
  memset(code, 0, sizeof(code));
}

// The factory list on the server holds the device ID and the hash of its key; the
// key itself is never shown.
void SerialConsole::cloud(const char* token) {
#if !SC_PRODUCTION
  if (token) {
    const char* why = "";
    if (!ctx_.cloud->bind(token, why)) io_->printf("Cannot join: %s\n", why);
    return;
  }
#else
  (void)token;
#endif
  io_->printf("Server:      %s (%s build)\nAccount:     %s%s%s\nConnection:  %s\n", kHasServer ? kApiUrl : "not set", kBuildName,
              ctx_.cloud->stateName(), ctx_.cloud->lastError()[0] ? ": " : "", ctx_.cloud->lastError(),
              ctx_.cloud->mqtt().stateName());
  uint8_t key[32];
  if (!ctx_.identity->cloudKey(key)) return;
  char hash[65];
  cloud::keyHashHex(key, hash);
  memset(key, 0, sizeof(key));
  io_->printf("Factory list: %s %s\n", ctx_.identity->deviceId(), hash);
}

void SerialConsole::provision(const char* arg) {
  if (arg && !strcasecmp(arg, "ez")) ctx_.wifi->requestProvisioning(ProvMode::SmartConfig);
  else if (arg && !strcasecmp(arg, "ap")) ctx_.wifi->requestProvisioning(ProvMode::SoftAp);
  else if (arg && !strcasecmp(arg, "stop")) ctx_.wifi->cancelProvisioning();
  else io_->println("Usage: provision <ez|ap|stop>");
}

void SerialConsole::clients(const char* arg) {
  if (arg && !strcasecmp(arg, "forget")) {
    ctx_.clients->clear();
    io_->println("All paired apps removed. Pair again with the setup code.");
    return;
  }
  io_->printf("%u paired app(s):\n", ctx_.clients->count());
  for (uint8_t i = 0; i < ctx_.clients->count(); ++i) {
    const ClientRegistry::Client& c = ctx_.clients->at(i);
    io_->printf("  %s  %s\n", c.id, c.name);
  }
}

void SerialConsole::printConfig() {
  JsonDocument doc;
  ConfigStore::toJson(*ctx_.cfg, doc.to<JsonObject>(), true);
  serializeJsonPretty(doc, *io_);
  io_->println();
}

void SerialConsole::applyPatch(const char* json) {
  JsonDocument patch;
  const DeserializationError err = deserializeJson(patch, json);
  if (err) {
    io_->printf("Invalid JSON: %s\n", err.c_str());
    return;
  }
  String errors;
  bool restarting = false;
  if (!ctx_.applyPatch(patch.as<JsonVariantConst>(), errors, restarting)) {
    io_->printf("Not saved:\n%s\n", errors.c_str());
    return;
  }
  io_->println(restarting ? "Saved, restarting." : "Saved and applied.");
}

void SerialConsole::execute(char* line) {
  char* rest = nullptr;
  char* cmd = strtok_r(line, " ", &rest);
  if (!cmd) return;
  auto next = [&rest]() { return strtok_r(nullptr, " ", &rest); };

  DeviceAction action;
#if SC_SHUTTERS
  uint8_t index;
#endif
  if (!strcasecmp(cmd, "help") || !strcmp(cmd, "?")) {
    help();
#if SC_SHUTTERS
  } else if ((!strcasecmp(cmd, "open") || !strcasecmp(cmd, "close") || !strcasecmp(cmd, "stop")) &&
             parseAction(cmd, action)) {
    if (parseShutter(next(), index) && !ctx_.shutters->command(index, action, 0, CommandSource::Serial))
      io_->println("Not done (see the log; 'status' may help)");
#endif
#if SC_LIGHTS
  } else if ((!strcasecmp(cmd, "on") || !strcasecmp(cmd, "off")) && parseAction(cmd, action)) {
    const char* n = next();
    Light* light = n ? Light::at(atoi(n) - 1) : nullptr;
    if (!light) io_->printf("No light %s (see 'status')\n", n ? n : "");
    else if (!light->command(action, 0, CommandSource::Serial)) io_->println("Not done (see the log)");
#endif
#if SC_SHUTTERS
  } else if (!strcasecmp(cmd, "pos") || !strcasecmp(cmd, "calibrate")) {
    const bool calibrate = !strcasecmp(cmd, "calibrate");
    if (!parseShutter(next(), index)) return;
    float pos;
    if (!parsePercent(next(), pos) || next()) {
      io_->println("Position must be 0..100");
    } else if (calibrate) {
      if (index == kAllShutters) {
        for (uint8_t i = 0; i < kMaxDevices; ++i)
          if (Shutter* s = Shutter::at(i)) s->calibrate(pos);
      } else {
        Shutter::at(index)->calibrate(pos);
      }
    } else {
      ctx_.shutters->command(index, DeviceAction::SetPosition, pos, CommandSource::Serial);
    }
#endif
#if SC_REMOTES
  } else if (!strcasecmp(cmd, "learn")) {
    const char* a = next();
    if (a && !strcasecmp(a, "cancel")) {
      ctx_.remotes->cancelLearn();
      return;
    }
    MotorCommand button;
    if (!parseShutter(a, index) || index == kAllShutters || !parseMotorCommand(next(), button)) {
      io_->println("Usage: learn <n> <up|stop|down>");
      return;
    }
    ctx_.remotes->startLearn(index, button, millis());
#endif
  } else if (!strcasecmp(cmd, "pairing")) {
    pairing();
  } else if (!strcasecmp(cmd, "cloud")) {
    cloud(next());
  } else if (!strcasecmp(cmd, "provision")) {
    provision(next());
  } else if (!strcasecmp(cmd, "clients")) {
    clients(next());
  } else if (!strcasecmp(cmd, "pins")) {
    pins();
  } else if (!strcasecmp(cmd, "status")) {
    status();
#if SC_REMOTES
  } else if (!strcasecmp(cmd, "rf")) {
    rf();
#endif
  } else if (!strcasecmp(cmd, "log")) {
    String text;
    Log::history(text);
    io_->print(text);
  } else if (!strcasecmp(cmd, "config")) {
    printConfig();
  } else if (!strcasecmp(cmd, "set")) {
    applyPatch(rest ? rest : "");
  } else if (!strcasecmp(cmd, "wifi")) {
    const char* ssid = next();
    const char* pass = next();
    if (!ssid) {
      io_->println("Usage: wifi <ssid> [password]   (SSIDs with spaces: use set {\"wifi\":{...}})");
      return;
    }
    JsonDocument p;
    p["wifi"]["ssid"] = ssid;
    p["wifi"]["password"] = pass ? pass : "";
    String json;
    serializeJson(p, json);
    applyPatch(json.c_str());
#if SC_HOME_ASSISTANT
  } else if (!strcasecmp(cmd, "mqtt")) {
    const char* host = next();
    if (!host) {
      io_->println("Usage: mqtt <host> [port] [user] [password]");
      return;
    }
    const char* port = next();
    const char* user = next();
    const char* pass = next();
    JsonDocument p;
    p["mqtt"]["host"] = host;
    if (port) p["mqtt"]["port"] = atoi(port);
    if (user) p["mqtt"]["user"] = user;
    if (pass) p["mqtt"]["password"] = pass;
    String json;
    serializeJson(p, json);
    applyPatch(json.c_str());
#endif
  } else if (!strcasecmp(cmd, "loglevel")) {
    LogLevel l;
    if (parseLogLevel(next(), l)) Log::setLevel(l);
    else io_->println("Usage: loglevel <debug|info|warn|error>");
  } else if (!strcasecmp(cmd, "restart")) {
    System::scheduleRestart(200, "serial command");
  } else if (!strcasecmp(cmd, "factory-reset")) {
    System::scheduleFactoryReset("serial command");
  } else {
    io_->printf("Unknown command \"%s\", type help\n", cmd);
  }
}

}  // namespace sc
