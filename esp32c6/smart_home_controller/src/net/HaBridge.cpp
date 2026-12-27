#include "../core/Build.h"
#if SC_HOME_ASSISTANT

#include "HaBridge.h"

#include <string.h>
#include <strings.h>

#include "../config/ConfigStore.h"
#include "../config/Defaults.h"
#include "../core/Hex.h"
#include "../core/Log.h"
#include "../core/System.h"
#include "../core/Version.h"
#include "../light/Light.h"
#include "../rf/RemoteControl.h"
#include "../rf/RfReceiver.h"
#include "../device/JsonCommand.h"
#include "../shutter/Shutter.h"
#include "WifiService.h"

namespace sc {
namespace {

constexpr const char* kTag = "ha";
constexpr uint32_t kDiagIntervalMs = 60000;
constexpr size_t kTopicLen = 160;
constexpr uint8_t kFixedCount = SC_REMOTES ? 6 : 4;  // see publishFixed()
constexpr uint8_t kDiscoveryPerLoop = 3;
constexpr int kDiscoveryOutboxLimit = 6000;  // bytes; pace discovery so the heap stays free

// Builds a JSON merge patch that sets `path` ("relay.dead_time_ms") to `value`
// (JSON text or a Home Assistant template). `list` ("shutters", "lights" or nullptr)
// puts it under that device: {"shutters":[{},{"relay":{"dead_time_ms":VALUE}}]}.
String patchFor(const char* path, const char* list, uint8_t index, const char* value) {
  String open, close;
  const char* p = path;
  while (true) {
    const char* dot = strchr(p, '.');
    const size_t len = dot ? static_cast<size_t>(dot - p) : strlen(p);
    open += "{\"";
    open += String(p).substring(0, len);
    open += "\":";
    close += '}';
    if (!dot) break;
    p = dot + 1;
  }
  String inner = open + value + close;
  if (!list) return inner;
  String out = String("{\"") + list + "\":[";
  for (uint8_t k = 0; k < index; ++k) out += "{},";
  out += inner;
  out += "]}";
  return out;
}

const char* componentOf(ha::Kind k) {
  switch (k) {
    case ha::Kind::Number: return "number";
    case ha::Kind::Switch: return "switch";
    case ha::Kind::Select: return "select";
    case ha::Kind::Text: return "text";
    case ha::Kind::Button: return "button";
  }
  return "";
}

String jsonPathOf(const char* path, const char* list, uint8_t index) {
  return list ? String(list) + "[" + index + "]." + path : String(path);
}

}  // namespace

void HaBridge::begin(const AppConfig& cfg, const ConfigStore& store, MqttService& mqtt, WifiService& wifi,
                     PatchHandler onPatch) {
  cfg_ = &cfg;
  store_ = &store;
  mqtt_ = &mqtt;
  wifi_ = &wifi;
  onPatch_ = std::move(onPatch);
  deviceUid(uid_, sizeof(uid_));
}

void HaBridge::topic(char* out, size_t cap, const char* suffix) const {
  snprintf(out, cap, "%s/%s", cfg_->mqtt.baseTopic, suffix);
}

void HaBridge::loop(uint32_t nowMs) {
  if (!mqtt_->configured()) return;

  if (mqtt_->takeConnectedEvent()) announce(nowMs);

  MqttService::Message m;
  while (mqtt_->receive(m)) handle(m);

  if (!mqtt_->connected()) return;

  for (uint8_t i = 0; i < kDiscoveryPerLoop && discoveryPending_; ++i) {
    if (mqtt_->outboxBytes() > kDiscoveryOutboxLimit) break;
    if (publishDiscoveryItem(discoveryNext_)) {
      ++discoveryNext_;
    } else {
      discoveryPending_ = false;
      SC_LOGI(kTag, "Home Assistant discovery sent (%u topics)", discoveryNext_);
    }
  }

  for (const Device* d = Device::first(); d; d = d->next()) {
    const uint8_t i = d->index();
    ChannelState s;
    d->state(s);
    if (s.revision == published_[i]) continue;
#if SC_SHUTTERS
    const bool moving = s.motion != ChannelMotion::Idle;
    // State changes go out at once; the position while moving at most every position_report_ms.
    const bool throttled = moving && lastMoving_[i] && elapsedMs(nowMs, lastPublishMs_[i]) < cfg_->mqtt.positionReportMs;
#else
    constexpr bool moving = false, throttled = false;
#endif
    // Marked as published only when the client took the message; otherwise
    // it is tried again on the next pass (outbox full) or after reconnecting.
    if (!throttled && publishState(*d)) {
      lastPublishMs_[i] = nowMs;
      lastMoving_[i] = moving;
    }
  }
  if (settingsDirty_ || store_->revision() != settingsRevision_) publishSettings();
#if SC_REMOTES
  if (remotes_->learnRevision() != learnRevision_) publishLearn();
#endif
  if (elapsedMs(nowMs, lastDiagMs_) >= kDiagIntervalMs) publishDiag(nowMs);
#if SC_REMOTES
  if (rx_->revision() != rfRevision_) publishLastRf();
#endif
}

void HaBridge::announce(uint32_t nowMs) {
  char t[kTopicLen];
  topic(t, sizeof(t), "+/set");
  mqtt_->subscribe(t, 1);
#if SC_SHUTTERS
  topic(t, sizeof(t), "+/set_position");
  mqtt_->subscribe(t, 1);
#endif
  topic(t, sizeof(t), "cmd");
  mqtt_->subscribe(t, 1);
  snprintf(t, sizeof(t), "%s/status", cfg_->mqtt.discoveryPrefix);  // Home Assistant restarted
  mqtt_->subscribe(t, 0);

  for (const Device* d = Device::first(); d; d = d->next()) {
    publishState(*d);
    lastPublishMs_[d->index()] = nowMs;
  }
  // After the states: a light that was on before a restart must not show as on again.
  topic(t, sizeof(t), "status");
  mqtt_->publish(t, "online", true, 1);
  publishSettings();
  publishDiag(nowMs);
#if SC_REMOTES
  publishLearn();
  publishLastRf();
#endif

  discoveryNext_ = 0;
  discoveryPending_ = true;  // sent a few at a time from loop()
  SC_LOGI(kTag, "Connected to Home Assistant under %s/", cfg_->mqtt.baseTopic);
}

// ------------------------------------------------------------ discovery

void HaBridge::startEntity(JsonDocument& doc, const char* id, const char* name) const {
  char buf[kTopicLen];
  doc["name"] = name;
  snprintf(buf, sizeof(buf), "%s_%s", uid_, id);
  doc["unique_id"] = buf;
  topic(buf, sizeof(buf), "status");
  doc["availability_topic"] = buf;
  JsonObject dev = doc["device"].to<JsonObject>();
  dev["identifiers"].to<JsonArray>().add(uid_);
  dev["name"] = cfg_->device.name;
  dev["manufacturer"] = "DIY";
  dev["model"] = kFirmwareName;
  dev["sw_version"] = kFirmwareVersion;
}

void HaBridge::sendDiscovery(const char* component, const char* id, const JsonDocument& doc) {
  char t[kTopicLen];
  snprintf(t, sizeof(t), "%s/%s/%s/%s/config", cfg_->mqtt.discoveryPrefix, component, uid_, id);
  String payload;
  serializeJson(doc, payload);
  mqtt_->publish(t, payload.c_str(), true, 1);
}

// Goes over every possible number, for shutters and for lights: the entities of a number
// that is not one are removed, in case it was used before. (Home Assistant sorts what it
// shows on a device page itself, so the order here does not matter.)
bool HaBridge::publishDiscoveryItem(uint16_t n) {
#if SC_SHUTTERS
  if (n < kMaxDevices) {
    publishCover(static_cast<uint8_t>(n));
    return true;
  }
  n -= kMaxDevices;
#endif
#if SC_LIGHTS
  if (n < kMaxDevices) {
    publishLight(static_cast<uint8_t>(n));
    return true;
  }
  n -= kMaxDevices;
#endif
  if (n < kFixedCount) {
    publishFixed(static_cast<uint8_t>(n));
    return true;
  }
  n -= kFixedCount;
#if SC_SHUTTERS
  size_t perShutter;
  const ha::Entity* se = ha::shutterEntities(perShutter);
  if (n < perShutter * kMaxDevices) {
    publishSetting(se[n % perShutter], "shutters", static_cast<uint8_t>(n / perShutter));
    return true;
  }
  n -= perShutter * kMaxDevices;
#endif
#if SC_LIGHTS
  size_t perLight;
  const ha::Entity* le = ha::lightEntities(perLight);
  if (n < perLight * kMaxDevices) {
    publishSetting(le[n % perLight], "lights", static_cast<uint8_t>(n / perLight));
    return true;
  }
  n -= perLight * kMaxDevices;
#endif
  size_t device;
  const ha::Entity* de = ha::deviceEntities(device);
  if (n < device) {
    publishSetting(de[n], nullptr, 0);
    return true;
  }
  n -= device;
  size_t retired;
  const ha::Retired* re = ha::retiredEntities(retired);
  for (size_t k = 0; k < retired; ++k) {
    const uint16_t copies = re[k].list ? kMaxDevices : 1;
    if (n >= copies) {
      n -= copies;
      continue;
    }
    char id[48];
    if (re[k].list) snprintf(id, sizeof(id), "%c%u_%s", re[k].list, static_cast<unsigned>(n + 1), re[k].id);
    else strlcpy(id, re[k].id, sizeof(id));
    clearDiscovery(re[k].component, id);
    return true;
  }
  return false;
}

void HaBridge::clearDiscovery(const char* component, const char* id) {
  char t[kTopicLen];
  snprintf(t, sizeof(t), "%s/%s/%s/%s/config", cfg_->mqtt.discoveryPrefix, component, uid_, id);
  mqtt_->publish(t, "", true, 1);  // an empty retained config removes the entity
}

#if SC_SHUTTERS
void HaBridge::publishCover(uint8_t i) {
  JsonDocument doc;
  char id[16], buf[kTopicLen];
  snprintf(id, sizeof(id), "shutter%u", i + 1);
  if (!Shutter::at(i)) return clearDiscovery("cover", id);
  startEntity(doc, id, cfg_->shutters[i].name);
  doc["device_class"] = "shutter";
  snprintf(buf, sizeof(buf), "%s/shutter%u/set", cfg_->mqtt.baseTopic, i + 1);
  doc["command_topic"] = buf;
  snprintf(buf, sizeof(buf), "%s/shutter%u/state", cfg_->mqtt.baseTopic, i + 1);
  doc["state_topic"] = buf;
  snprintf(buf, sizeof(buf), "%s/shutter%u/position", cfg_->mqtt.baseTopic, i + 1);
  doc["position_topic"] = buf;
  snprintf(buf, sizeof(buf), "%s/shutter%u/set_position", cfg_->mqtt.baseTopic, i + 1);
  doc["set_position_topic"] = buf;
  doc["payload_open"] = "OPEN";
  doc["payload_close"] = "CLOSE";
  doc["payload_stop"] = "STOP";
  doc["state_open"] = "open";
  doc["state_opening"] = "opening";
  doc["state_closed"] = "closed";
  doc["state_closing"] = "closing";
  doc["state_stopped"] = "stopped";
  doc["position_open"] = 100;
  doc["position_closed"] = 0;
  doc["optimistic"] = false;
  doc["qos"] = 1;
  sendDiscovery("cover", id, doc);
}
#endif

#if SC_LIGHTS
void HaBridge::publishLight(uint8_t i) {
  JsonDocument doc;
  char id[16], buf[kTopicLen];
  snprintf(id, sizeof(id), "light%u", i + 1);
  if (!Light::at(i)) return clearDiscovery("light", id);
  startEntity(doc, id, cfg_->lights[i].name);
  snprintf(buf, sizeof(buf), "%s/light%u/set", cfg_->mqtt.baseTopic, i + 1);
  doc["command_topic"] = buf;
  snprintf(buf, sizeof(buf), "%s/light%u/state", cfg_->mqtt.baseTopic, i + 1);
  doc["state_topic"] = buf;
  doc["payload_on"] = "ON";
  doc["payload_off"] = "OFF";
  doc["optimistic"] = false;
  doc["qos"] = 1;
  sendDiscovery("light", id, doc);
}
#endif

// Status entities that are not settings.
void HaBridge::publishFixed(uint8_t which) {
  JsonDocument doc;
  char buf[kTopicLen];
  switch (which) {
    case 0:
      startEntity(doc, "rssi", "Wi-Fi signal");
      topic(buf, sizeof(buf), "diag");
      doc["state_topic"] = buf;
      doc["value_template"] = "{{ value_json.rssi }}";
      doc["device_class"] = "signal_strength";
      doc["unit_of_measurement"] = "dBm";
      doc["state_class"] = "measurement";
      doc["entity_category"] = "diagnostic";
      sendDiscovery("sensor", "rssi", doc);
      break;
    case 1:
      startEntity(doc, "ip", "IP address");
      topic(buf, sizeof(buf), "diag");
      doc["state_topic"] = buf;
      doc["value_template"] = "{{ value_json.ip }}";
      doc["icon"] = "mdi:ip-network";
      doc["entity_category"] = "diagnostic";
      sendDiscovery("sensor", "ip", doc);
      break;
    case 2:
      startEntity(doc, "restart", "Restart");
      topic(buf, sizeof(buf), "cmd");
      doc["command_topic"] = buf;
      doc["payload_press"] = "restart";
      doc["device_class"] = "restart";
      doc["entity_category"] = "config";
      sendDiscovery("button", "restart", doc);
      break;
    case 3:
      startEntity(doc, "open_setup", "Start AP mode (Wi-Fi setup)");
      topic(buf, sizeof(buf), "cmd");
      doc["command_topic"] = buf;
      doc["payload_press"] = "setup";
      doc["icon"] = "mdi:wifi-cog";
      doc["entity_category"] = "config";
      sendDiscovery("button", "open_setup", doc);
      break;
#if SC_REMOTES
    case 4:
      startEntity(doc, "rf_last", "Last remote code");
      topic(buf, sizeof(buf), "rf/last");
      doc["state_topic"] = buf;
      doc["json_attributes_topic"] = buf;
      doc["value_template"] = "{{ value_json.code }}";
      doc["icon"] = "mdi:remote";
      doc["entity_category"] = "diagnostic";
      sendDiscovery("sensor", "rf_last", doc);
      break;
    case 5:
      startEntity(doc, "learn", "Remote learning");
      topic(buf, sizeof(buf), "learn");
      doc["state_topic"] = buf;
      doc["icon"] = "mdi:remote";
      sendDiscovery("sensor", "learn", doc);
      break;
#endif
  }
}

void HaBridge::publishSetting(const ha::Entity& e, const char* list, uint8_t index) {
  char id[48], name[96], buf[kTopicLen];
  if (list) {  // of a shutter ("s1_...") or a light ("l1_...")
    const char* device = nullptr;  // its name; nullptr: there is none with this number
#if SC_SHUTTERS
    if (list[0] == 's' && Shutter::at(index)) device = cfg_->shutters[index].name;
#endif
#if SC_LIGHTS
    if (list[0] == 'l' && Light::at(index)) device = cfg_->lights[index].name;
#endif
    snprintf(id, sizeof(id), "%c%u_%s", list[0], index + 1, e.id);
    if (!device) return clearDiscovery(componentOf(e.kind), id);
    snprintf(name, sizeof(name), "%s %s", device, e.name);
  } else {
    strlcpy(id, e.id, sizeof(id));
    strlcpy(name, e.name, sizeof(name));
  }

  JsonDocument doc;
  startEntity(doc, id, name);
  doc["entity_category"] = "config";
  if (e.icon) doc["icon"] = e.icon;
  if (e.advanced) doc["enabled_by_default"] = false;

  if (e.kind == ha::Kind::Button) {
    topic(buf, sizeof(buf), "cmd");
    doc["command_topic"] = buf;
    char press[48];
    snprintf(press, sizeof(press), e.path, static_cast<unsigned>(index + 1));
    doc["payload_press"] = press;
    sendDiscovery("button", id, doc);
    return;
  }

  topic(buf, sizeof(buf), "settings");
  doc["state_topic"] = buf;
  topic(buf, sizeof(buf), "settings/set");
  doc["command_topic"] = buf;
  const String value = String("value_json.") + jsonPathOf(e.path, list, index);

  switch (e.kind) {
    case ha::Kind::Number:
      doc["value_template"] = String("{{ ") + value + " }}";
      doc["command_template"] = patchFor(e.path, list, index, "{{ value }}");
      doc["min"] = e.min;
      doc["max"] = e.max;
      doc["step"] = e.step;
      doc["mode"] = "box";
      if (e.unit[0]) doc["unit_of_measurement"] = e.unit;
      sendDiscovery("number", id, doc);
      break;
    case ha::Kind::Switch:
      doc["value_template"] = String("{{ 'ON' if ") + value + " else 'OFF' }}";
      doc["state_on"] = "ON";
      doc["state_off"] = "OFF";
      doc["payload_on"] = patchFor(e.path, list, index, "true");
      doc["payload_off"] = patchFor(e.path, list, index, "false");
      sendDiscovery("switch", id, doc);
      break;
    case ha::Kind::Select: {
      doc["value_template"] = String("{{ ") + value + " }}";
      doc["command_template"] = patchFor(e.path, list, index, "\"{{ value }}\"");
      JsonArray options = doc["options"].to<JsonArray>();
      String all = e.extra;
      int start = 0;
      while (start <= static_cast<int>(all.length())) {
        int bar = all.indexOf('|', start);
        if (bar < 0) bar = all.length();
        options.add(all.substring(start, bar));
        start = bar + 1;
      }
      sendDiscovery("select", id, doc);
      break;
    }
    case ha::Kind::Text:
      doc["value_template"] = String("{{ ") + value + " }}";
      doc["command_template"] = patchFor(e.path, list, index, "{{ value | tojson }}");
      doc["min"] = static_cast<int>(e.min);
      doc["max"] = static_cast<int>(e.max);
      if (e.extra) doc["pattern"] = e.extra;
      if (e.password) doc["mode"] = "password";
      sendDiscovery("text", id, doc);
      break;
    case ha::Kind::Button:
      break;
  }
}

// ------------------------------------------------------------ states

bool HaBridge::publishState(const Device& d) {
#if SC_SHUTTERS
  if (d.capability() == Capability::Cover) return publishShutter(d.index());
#endif
#if SC_LIGHTS
  ChannelState s;
  d.state(s);
  char t[kTopicLen], suffix[32];
  snprintf(suffix, sizeof(suffix), "light%u/state", d.number());
  topic(t, sizeof(t), suffix);
  if (!mqtt_->publish(t, s.on ? "ON" : "OFF", true, 1)) return false;
  published_[d.index()] = s.revision;
#endif
  return true;
}

#if SC_SHUTTERS
bool HaBridge::publishShutter(uint8_t i) {
  const ShutterModel& s = Shutter::at(i)->model();
  char t[kTopicLen];
  char suffix[32];
  char value[8];
  snprintf(suffix, sizeof(suffix), "shutter%u/state", i + 1);
  topic(t, sizeof(t), suffix);
  // "None" is Home Assistant's word for an unknown state. An empty position removes
  // the old one from the broker; Home Assistant ignores the message itself.
  const bool unknown = !s.positionKnown();
  bool ok = mqtt_->publish(t, unknown && s.motion() == ShutterModel::Motion::Idle ? "None" : s.stateName(), true, 1);
  snprintf(suffix, sizeof(suffix), "shutter%u/position", i + 1);
  topic(t, sizeof(t), suffix);
  if (unknown) value[0] = '\0';
  else snprintf(value, sizeof(value), "%u", s.positionPercent());
  ok &= mqtt_->publish(t, value, true, 1);
  if (ok) published_[i] = s.revision();
  return ok;
}
#endif

void HaBridge::publishSettings() {
  settingsRevision_ = store_->revision();
  settingsDirty_ = false;
  JsonDocument doc;
  ConfigStore::toJson(*cfg_, doc.to<JsonObject>(), true);
  // The connection itself is set on the setup page and is not shown in Home Assistant.
  doc["wifi"].remove("ssid");
  doc["wifi"].remove("password");
  doc["mqtt"].remove("host");
  doc["mqtt"].remove("user");
  doc["mqtt"].remove("password");
  String payload;
  serializeJson(doc, payload);
  char t[kTopicLen];
  topic(t, sizeof(t), "settings");
  mqtt_->publish(t, payload.c_str(), true, 1);
}

#if SC_REMOTES
void HaBridge::publishLearn() {
  learnRevision_ = remotes_->learnRevision();
  const RemoteControl::LearnStatus& l = remotes_->learnStatus();
  char t[kTopicLen];
  topic(t, sizeof(t), "learn");
  mqtt_->publish(t, l.message[0] ? l.message : "Idle", true, 1);
}
#endif

void HaBridge::publishDiag(uint32_t nowMs) {
  lastDiagMs_ = nowMs;
  JsonDocument doc;
  doc["rssi"] = wifi_->rssi();
  doc["uptime_s"] = nowMs / 1000;
  doc["ip"] = wifi_->ip().toString();
  doc["heap"] = ESP.getFreeHeap();
  doc["version"] = kFirmwareVersion;
  String payload;
  serializeJson(doc, payload);
  char t[kTopicLen];
  topic(t, sizeof(t), "diag");
  mqtt_->publish(t, payload.c_str(), true, 0);
}

#if SC_REMOTES
void HaBridge::publishLastRf() {
  rfRevision_ = rx_->revision();
  if (rx_->recentCount() == 0) return;
  const RfEvent& e = rx_->recent(0);
  char hex[17];
  toHex(e.code, 16, hex);
  JsonDocument doc;
  doc["code"] = hex;
  char part[9];
  toHex(aok::remoteIdOf(e.code), 6, part);
  doc["remote_id"] = part;
  toHex(aok::channelOf(e.code), 4, part);
  doc["channel"] = part;
  toHex(aok::commandOf(e.code), 2, part);
  doc["command"] = part;
  uint8_t shutter;
  MotorCommand button;
  bool release;
  if (remotes_->identify(e.code, shutter, button, release)) {
    doc["shutter"] = cfg_->shutters[shutter].name;
    doc["button"] = String(toString(button)) + (release ? " release" : "");
  }
  String payload;
  serializeJson(doc, payload);
  char t[kTopicLen];
  topic(t, sizeof(t), "rf/last");
  mqtt_->publish(t, payload.c_str(), false, 0);
}
#endif

// ------------------------------------------------------------ commands

void HaBridge::handle(const MqttService::Message& m) {
  // Home Assistant came (back) online: send discovery and states again.
  char t[kTopicLen];
  snprintf(t, sizeof(t), "%s/status", cfg_->mqtt.discoveryPrefix);
  if (!strcmp(m.topic, t)) {
    if (!strcasecmp(m.payload, "online")) announce(millis());
    return;
  }

  const size_t baseLen = strlen(cfg_->mqtt.baseTopic);
  if (strncmp(m.topic, cfg_->mqtt.baseTopic, baseLen) != 0 || m.topic[baseLen] != '/') return;
  const char* rest = m.topic + baseLen + 1;

  if (!strcmp(rest, "cmd")) return handleCommand(m.payload);
  if (!strcmp(rest, "settings/set")) {
    JsonDocument patch;
    const DeserializationError err = deserializeJson(patch, m.payload);
    if (err) {
      SC_LOGW(kTag, "Ignored settings patch (%s): %s", err.c_str(), m.payload);
      settingsRejected();
      return;
    }
    SC_LOGI(kTag, "Settings from Home Assistant: %s", m.payload);
    onPatch_(patch.as<JsonVariantConst>());
    return;
  }

  const char* what = "";
  Device* device = Device::ofTopic(rest, what);
  if (!device) {
    SC_LOGW(kTag, "Unknown topic %s", m.topic);
    return;
  }
  auto run = [&](DeviceAction a, float position) {
    if (expired(a, m.atMs, millis())) SC_LOGW(kTag, "Device %u: ignored an old command", device->number());
    else device->command(a, position, CommandSource::Mqtt);
  };

  if (!strcmp(what, "set") && m.payload[0] == '{') {
    handleJsonCommand(*device, m);
  } else if (!strcmp(what, "set")) {
    DeviceAction a;
    if (parseAction(m.payload, a)) run(a, 0);
    else SC_LOGW(kTag, "Bad payload \"%s\" on %s", m.payload, m.topic);
#if SC_SHUTTERS
  } else if (!strcmp(what, "set_position")) {
    float p;
    if (parsePercent(m.payload, p)) run(DeviceAction::SetPosition, p);
    else SC_LOGW(kTag, "Bad position \"%s\"", m.payload);
#endif
  }
}

void HaBridge::handleJsonCommand(Device& d, const MqttService::Message& m) {
  JsonCommand c;
  if (!parseJsonCommand(m.payload, c)) {
    SC_LOGW(kTag, "Device %u: bad JSON command", d.number());
    return;
  }
  if (expired(c.action, m.atMs, millis())) {
    SC_LOGW(kTag, "Device %u: ignored an old command", d.number());
    return;
  }
  if (duplicate_ && duplicate_(c.id, millis())) {
    SC_LOGI(kTag, "Device %u: command %s already executed, ignored", d.number(), c.id);
    return;
  }
  d.command(c.action, c.position, CommandSource::Mqtt);
}

void HaBridge::handleCommand(const char* payload) {
#if SC_REMOTES
  char a[16] = {};
#endif
#if SC_SHUTTERS
  unsigned n = 0;
  float value = 0;
#endif
  if (!strcasecmp(payload, "restart")) {
    System::scheduleRestart(500, "Home Assistant");
  } else if (!strcasecmp(payload, "setup")) {
    wifi_->requestProvisioning(ProvMode::SoftAp);  // secured AP mode with the setup page
#if SC_REMOTES
  } else if (sscanf(payload, "learn %15s", a) == 1 && !strcasecmp(a, "cancel")) {
    remotes_->cancelLearn();
  } else if (sscanf(payload, "learn %u %15s", &n, a) == 2 && Shutter::at(static_cast<int>(n) - 1)) {
    MotorCommand button;
    if (parseMotorCommand(a, button)) remotes_->startLearn(static_cast<uint8_t>(n - 1), button, millis());
    else SC_LOGW(kTag, "Unknown button \"%s\"", a);
#endif
#if SC_SHUTTERS
  } else if (sscanf(payload, "calibrate %u %f", &n, &value) == 2 && Shutter::at(static_cast<int>(n) - 1) && value >= 0.0f &&
             value <= 100.0f) {
    Shutter::at(static_cast<int>(n) - 1)->calibrate(value);
#endif
  } else {
    SC_LOGW(kTag, "Unknown command \"%s\"", payload);
  }
}

}  // namespace sc

#endif  // SC_HOME_ASSISTANT
