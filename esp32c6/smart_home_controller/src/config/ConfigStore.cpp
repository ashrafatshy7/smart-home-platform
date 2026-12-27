#include "ConfigStore.h"

#include <Preferences.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <new>

#include "../core/Hex.h"
#include "../core/Log.h"
#include "Defaults.h"
#include "PinRules.h"
#include "WiringStore.h"

namespace sc {
namespace {

constexpr const char* kTag = "config";
constexpr const char* kNamespace = "sc_cfg";
constexpr const char* kKey = "json";
constexpr uint8_t kSchemaVersion = 7;

void addLine(String& s, const String& line) {
  if (s.length()) s += '\n';
  s += line;
}

// ------------------------------------------------------------ JSON reading

// Reads typed values from one JSON object, with range checks. A missing key
// leaves the target unchanged; a wrong value is reported with its full path.
class Reader {
 public:
  Reader(JsonObjectConst obj, const String& path, String& errors) : obj_(obj), path_(path), errors_(errors) {}

  bool has(const char* key) const { return !obj_.isNull() && !obj_[key].isNull(); }

  Reader child(const char* key) const { return Reader(obj_[key].as<JsonObjectConst>(), path(key), errors_); }

  template <typename T>
  void integer(const char* key, T& out, long min, long max) {
    if (!has(key)) return;
    long v;
    if (!toLong(obj_[key], v)) return fail(key, "must be a whole number");
    if (v < min || v > max) return fail(key, rangeText(min, max));
    out = static_cast<T>(v);
  }

  // Seconds in the JSON, milliseconds in the struct (decimals allowed, e.g. 24.5).
  void seconds(const char* key, uint32_t& outMs, float minS, float maxS) {
    if (!has(key)) return;
    float s;
    if (!toFloat(obj_[key], s)) return fail(key, "must be a number of seconds");
    if (!(s >= minS && s <= maxS)) {
      return fail(key, String("must be between ") + String(minS, 1) + " and " + String(maxS, 1) + " seconds");
    }
    outMs = static_cast<uint32_t>(lroundf(s * 1000.0f));
  }

  void boolean(const char* key, bool& out) {
    if (!has(key)) return;
    JsonVariantConst v = obj_[key];
    if (v.is<bool>()) out = v.as<bool>();
    else if (v.is<long>()) out = v.as<long>() != 0;
    else if (v.is<const char*>() && (!strcasecmp(v.as<const char*>(), "true") || !strcmp(v.as<const char*>(), "1")))
      out = true;
    else if (v.is<const char*>() && (!strcasecmp(v.as<const char*>(), "false") || !strcmp(v.as<const char*>(), "0")))
      out = false;
    else fail(key, "must be true or false");
  }

  void text(const char* key, char* out, size_t cap) {
    if (!has(key)) return;
    JsonVariantConst v = obj_[key];
    if (!v.is<const char*>()) return fail(key, "must be text");
    const char* s = v.as<const char*>();
    if (strlen(s) >= cap) return fail(key, String("is longer than ") + (cap - 1) + " characters");
    strlcpy(out, s, cap);
  }

  // Hex text such as "A31000"; exactly `digits` long when exact is set.
  void hex(const char* key, uint32_t& out, uint8_t digits) {
    if (!has(key)) return;
    uint64_t v;
    JsonVariantConst j = obj_[key];
    if (!j.is<const char*>() || !parseHex(j.as<const char*>(), v, digits))
      return fail(key, String("must be hex, up to ") + digits + " digits");
    out = static_cast<uint32_t>(v);
  }

  // One command byte as hex ("43"); "" means "not set".
  void commandByte(const char* key, int16_t& out) {
    if (!has(key)) return;
    JsonVariantConst j = obj_[key];
    if (j.is<const char*>() && j.as<const char*>()[0] == '\0') {
      out = kNoCode;
      return;
    }
    uint64_t v;
    if (!j.is<const char*>() || !parseHex(j.as<const char*>(), v, 2))
      return fail(key, "must be one hex byte (e.g. \"43\") or empty");
    out = static_cast<int16_t>(v);
  }

  // The first entry of a list of GPIO numbers (an empty list = no pin).
  void firstPin(const char* key, int8_t& out) {
    if (!has(key)) return;
    JsonArrayConst a = obj_[key].as<JsonArrayConst>();
    if (a.isNull()) return fail(key, "must be a list of GPIO numbers");
    long p = kNoPin;
    if (a.size() && (!toLong(a[0], p) || p < -1 || p > 63)) return fail(key, "must contain GPIO numbers (-1 = unused)");
    out = static_cast<int8_t>(p);
  }

  String path(const char* key) const { return path_.length() ? path_ + "." + key : String(key); }

 private:
  static bool toLong(JsonVariantConst v, long& out) {
    if (v.is<long>()) {
      out = v.as<long>();
      return true;
    }
    if (v.is<double>()) {
      const double d = v.as<double>();
      if (d != floor(d)) return false;
      out = static_cast<long>(d);
      return true;
    }
    if (v.is<const char*>()) {
      const char* s = v.as<const char*>();
      char* end = nullptr;
      out = strtol(s, &end, 10);
      return end != s && *end == '\0';
    }
    return false;
  }

  static bool toFloat(JsonVariantConst v, float& out) {
    if (v.is<double>()) {
      out = v.as<float>();
      return true;
    }
    if (v.is<const char*>()) {
      const char* s = v.as<const char*>();
      char* end = nullptr;
      out = strtof(s, &end);
      return end != s && *end == '\0';
    }
    return false;
  }

  static String rangeText(long min, long max) { return String("must be between ") + min + " and " + max; }

  void fail(const char* key, const String& why) { addLine(errors_, path(key) + " " + why); }

  JsonObjectConst obj_;
  String path_;
  String& errors_;
};

void hexOut(JsonObject o, const char* key, uint32_t value, uint8_t digits) {
  char buf[9];
  toHex(value, digits, buf);
  o[key] = buf;
}

void commandOut(JsonObject o, const char* key, int16_t value) {
  if (value == kNoCode) {
    o[key] = "";
    return;
  }
  hexOut(o, key, static_cast<uint32_t>(value), 2);
}

// double, so 23.3 s is written as 23.3 and not 23.29999924.
double msToS(uint32_t ms) { return static_cast<double>(ms) / 1000.0; }

// ------------------------------------------------------------ JSON merge

bool isSecretMask(JsonVariantConst v) {
  return v.is<const char*>() && strcmp(v.as<const char*>(), ConfigStore::kSecretMask) == 0;
}

// Objects are merged key by key and lists element by element (by position, never
// shortened), so a patch only has to contain what changes: {"shutters":[{},{"x":1}]}
// changes shutter 2 only.
template <typename TTarget>
void mergeInto(TTarget target, JsonVariantConst src) {
  if (src.is<JsonObjectConst>()) {
    JsonObject o = target.template is<JsonObject>() ? target.template as<JsonObject>() : target.template to<JsonObject>();
    for (JsonPairConst kv : src.as<JsonObjectConst>()) mergeInto(o[kv.key()], kv.value());
  } else if (src.is<JsonArrayConst>()) {
    JsonArrayConst s = src.as<JsonArrayConst>();
    JsonArray a = target.template is<JsonArray>() ? target.template as<JsonArray>() : target.template to<JsonArray>();
    for (size_t i = 0; i < s.size(); ++i) {
      if (i < a.size()) mergeInto(a[i], s[i]);
      else mergeInto(a.template add<JsonVariant>(), s[i]);
    }
  } else if (!isSecretMask(src)) {
    target.set(src);
  }
}

// ------------------------------------------------------------ pin bookkeeping

class PinUsage {
 public:
  PinUsage(String& errors, String& warnings) : errors_(errors), warnings_(warnings) {}

  void claim(int pin, pins::Use use, const String& owner) {
    if (pin == kNoPin) return;
    if (const char* p = pins::problem(pin, use)) {
      addLine(errors_, owner + ": GPIO " + pin + " " + p);
      return;
    }
    for (uint8_t i = 0; i < count_; ++i) {
      if (pins_[i] == pin) {
        addLine(errors_, owner + ": GPIO " + pin + " is already used by " + owners_[i]);
        return;
      }
    }
    if (const char* c = pins::caution(pin, use)) addLine(warnings_, owner + ": GPIO " + pin + " " + c);
    if (count_ < kCap) {
      pins_[count_] = static_cast<int8_t>(pin);
      owners_[count_] = owner;
      ++count_;
    }
  }

  void claimShutter(const ShutterConfig& s, const String& path) {
    if (s.relay.upPin == kNoPin || s.relay.downPin == kNoPin)
      addLine(errors_, path + ".relay: up_pin and down_pin are required");
    claim(s.relay.upPin, pins::Use::Output, path + ".relay.up_pin");
    claim(s.relay.downPin, pins::Use::Output, path + ".relay.down_pin");
    claim(s.buttons.up, pins::Use::Input, path + ".buttons.up");
    claim(s.buttons.stop, pins::Use::Input, path + ".buttons.stop");
    claim(s.buttons.down, pins::Use::Input, path + ".buttons.down");
  }

  void claimLight(const LightConfig& l, const String& path) {
    if (l.relayPin == kNoPin) addLine(errors_, path + ".relay: pin is required");
    claim(l.relayPin, pins::Use::Output, path + ".relay.pin");
    claim(l.buttonPin, pins::Use::Input, path + ".button");
  }

  void claimBoard(const AppConfig& c) {
    claim(c.device.resetPin, pins::Use::ResetButton, "device.reset_pin");
    claim(c.led.pin, pins::Use::Led, "led.pin");
    claim(c.rf.rxPin, pins::Use::Input, "rf.rx_pin");
  }

  uint8_t count() const { return count_; }
  void giveBack(uint8_t count) { count_ = count; }  // everything claimed after count() was `count`

 private:
  static constexpr uint8_t kCap = 40;
  int8_t pins_[kCap] = {};
  String owners_[kCap];
  uint8_t count_ = 0;
  String& errors_;
  String& warnings_;
};

String shutterPath(uint8_t index) { return String("shutters[") + (index + 1) + "]"; }
String lightPath(uint8_t index) { return String("lights[") + (index + 1) + "]"; }

DeviceMask presentShutters(const AppConfig& c) {
  DeviceMask mask = 0;
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (c.shutters[i].present) mask |= DeviceMask{1} << i;
  return mask;
}

DeviceMask presentDevices(const AppConfig& c) {
  DeviceMask mask = presentShutters(c);
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (c.lights[i].present) mask |= DeviceMask{1} << i;
  return mask;
}

// Pins from the constructors that cannot be used (taken, or not on this chip) are a
// mistake in the sketch, not in the settings: only that device is left out, everything
// else keeps working. The devices that are not in `mayLeave` get their pins first.
void leaveOutConflicts(AppConfig& c, DeviceMask mayLeave, String& messages) {
  String errors, unused;
  PinUsage pins(errors, unused);
  pins.claimBoard(c);
  for (const bool sure : {true, false}) {
    for (uint8_t i = 0; i < kMaxDevices; ++i) {
      ShutterConfig& s = c.shutters[i];
      LightConfig& l = c.lights[i];
      if (!(s.present || l.present) || sure == static_cast<bool>(mayLeave >> i & 1)) continue;
      const uint8_t count = pins.count();
      errors = "";
      if (s.present) pins.claimShutter(s, shutterPath(i));
      else pins.claimLight(l, lightPath(i));
      if (sure || errors.length() == 0) continue;
      pins.giveBack(count);
      addLine(messages, String(s.present ? "Shutter " : "Light ") + (i + 1) +
                            " is not used, check its pins in the sketch:\n" + errors);
      s.present = l.present = false;
    }
  }
}

bool validHostname(const char* h) {
  const size_t n = strlen(h);
  if (n == 0 || n > 31 || h[0] == '-' || h[n - 1] == '-') return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = h[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

bool validTopic(const char* t) {
  const size_t n = strlen(t);
  if (n == 0 || t[0] == '/' || t[n - 1] == '/') return false;
  return strpbrk(t, "+# ") == nullptr;
}

}  // namespace

// ============================================================ toJson / fromJson

void ConfigStore::toJson(const AppConfig& c, JsonObject root, bool mask) {
  auto secret = [mask](const char* s) -> const char* { return (mask && s[0]) ? kSecretMask : s; };
  root["version"] = kSchemaVersion;

  // Shutters first: they are what is edited most (travel times, pins, remotes).
  JsonArray shutters = root["shutters"].to<JsonArray>();
  uint8_t count = 0;
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (c.shutters[i].present) count = i + 1;
  for (uint8_t i = 0; i < count; ++i) {
    const ShutterConfig& s = c.shutters[i];
    JsonObject o = shutters.add<JsonObject>();
    if (!s.present) continue;
    o["name"] = s.name;
    o["travel_up_s"] = msToS(s.travelUpMs);
    o["travel_down_s"] = msToS(s.travelDownMs);
    o["end_overrun_s"] = msToS(s.endOverrunMs);

    JsonObject rl = o["relay"].to<JsonObject>();
    rl["up_pin"] = s.relay.upPin;
    rl["down_pin"] = s.relay.downPin;
    rl["up_active_high"] = s.relay.upActiveHigh;
    rl["down_active_high"] = s.relay.downActiveHigh;
    rl["dead_time_ms"] = s.relay.deadTimeMs;

    JsonObject btn = o["buttons"].to<JsonObject>();
    btn["up"] = s.buttons.up;
    btn["stop"] = s.buttons.stop;
    btn["down"] = s.buttons.down;

    JsonObject rc = o["remote"].to<JsonObject>();
    rc["listen"] = s.rf.listen;
    hexOut(rc, "remote_id", s.rf.remoteId, 6);
    hexOut(rc, "channel", s.rf.channel, 4);
    commandOut(rc, "up", s.rf.up);
    commandOut(rc, "up_release", s.rf.upRelease);
    commandOut(rc, "stop", s.rf.stop);
    commandOut(rc, "stop_release", s.rf.stopRelease);
    commandOut(rc, "down", s.rf.down);
    commandOut(rc, "down_release", s.rf.downRelease);
  }

  JsonArray lights = root["lights"].to<JsonArray>();
  count = 0;
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if (c.lights[i].present) count = i + 1;
  for (uint8_t i = 0; i < count; ++i) {
    const LightConfig& s = c.lights[i];
    JsonObject o = lights.add<JsonObject>();
    if (!s.present) continue;
    o["name"] = s.name;
    JsonObject rl = o["relay"].to<JsonObject>();
    rl["pin"] = s.relayPin;
    rl["active_high"] = s.relayActiveHigh;
    o["button"] = s.buttonPin;
  }

  JsonObject d = root["device"].to<JsonObject>();
  d["name"] = c.device.name;
  d["hostname"] = c.device.hostname;
  d["ota_password"] = secret(c.device.otaPassword);
  d["log_level"] = toString(static_cast<LogLevel>(c.device.logLevel));
  d["reset_pin"] = c.device.resetPin;
  d["reset_hold_s"] = c.device.resetHoldS;

  JsonObject w = root["wifi"].to<JsonObject>();
  w["ssid"] = c.wifi.ssid;
  w["password"] = secret(c.wifi.password);
  w["ap_password"] = secret(c.wifi.apPassword);
  w["connect_timeout_s"] = c.wifi.connectTimeoutS;
  w["ap_retry_s"] = c.wifi.apRetryS;

  JsonObject pv = root["provisioning"].to<JsonObject>();
  pv["smartconfig_timeout_s"] = c.prov.smartConfigTimeoutS;
  pv["softap_timeout_s"] = c.prov.softApTimeoutS;
  pv["smartconfig_fallback_softap"] = c.prov.fallbackToSoftAp;
  pv["softap_when_unconfigured"] = c.prov.softApWhenUnconfigured;
  pv["pairing_window_s"] = c.prov.pairingWindowS;

  JsonObject m = root["mqtt"].to<JsonObject>();
  m["host"] = c.mqtt.host;
  m["port"] = c.mqtt.port;
  m["user"] = c.mqtt.user;
  m["password"] = secret(c.mqtt.password);
  m["base_topic"] = c.mqtt.baseTopic;
  m["discovery_prefix"] = c.mqtt.discoveryPrefix;
  m["keepalive_s"] = c.mqtt.keepaliveS;
  m["position_report_ms"] = c.mqtt.positionReportMs;

  JsonObject r = root["rf"].to<JsonObject>();
  r["rx_pin"] = c.rf.rxPin;
  r["rx_glitch_us"] = c.rf.glitchUs;
  r["press_end_ms"] = c.rf.pressEndMs;
  JsonObject t = r["timing"].to<JsonObject>();
  hexOut(t, "start_byte", c.rf.timing.startByte, 2);
  t["start_us"] = c.rf.timing.startUs;
  t["start_gap_us"] = c.rf.timing.startGapUs;
  t["short_us"] = c.rf.timing.shortUs;
  t["long_us"] = c.rf.timing.longUs;
  t["closing_us"] = c.rf.timing.closingUs;
  t["silence_us"] = c.rf.timing.silenceUs;

  JsonObject b = root["buttons"].to<JsonObject>();
  b["debounce_ms"] = c.buttons.debounceMs;
  b["long_press_ms"] = c.buttons.longPressMs;
  b["long_press_all"] = c.buttons.longPressAll;

  JsonObject l = root["led"].to<JsonObject>();
  l["pin"] = c.led.pin;
  l["brightness"] = c.led.brightness;
}

void ConfigStore::fromJson(JsonObjectConst root, AppConfig& c, String& errors) {
  Reader top(root, "", errors);

  {
    Reader d = top.child("device");
    d.text("name", c.device.name, sizeof(c.device.name));
    d.text("hostname", c.device.hostname, sizeof(c.device.hostname));
    d.text("admin_password", c.device.otaPassword, sizeof(c.device.otaPassword));  // name before 1.1
    d.text("ota_password", c.device.otaPassword, sizeof(c.device.otaPassword));
    if (d.has("log_level")) {
      LogLevel lvl;
      if (parseLogLevel(root["device"]["log_level"].as<const char*>(), lvl)) c.device.logLevel = static_cast<uint8_t>(lvl);
      else addLine(errors, "device.log_level must be debug, info, warn or error");
    }
    d.integer("reset_pin", c.device.resetPin, -1, 63);
    d.integer("reset_hold_s", c.device.resetHoldS, 2, 60);
  }
  {
    Reader w = top.child("wifi");
    w.text("ssid", c.wifi.ssid, sizeof(c.wifi.ssid));
    w.text("password", c.wifi.password, sizeof(c.wifi.password));
    w.text("ap_password", c.wifi.apPassword, sizeof(c.wifi.apPassword));
    w.integer("connect_timeout_s", c.wifi.connectTimeoutS, 5, 3600);
    w.integer("ap_retry_s", c.wifi.apRetryS, 10, 3600);
  }
  {
    Reader pv = top.child("provisioning");
    pv.integer("smartconfig_timeout_s", c.prov.smartConfigTimeoutS, 20, 600);
    pv.integer("softap_timeout_s", c.prov.softApTimeoutS, 60, 3600);
    pv.boolean("smartconfig_fallback_softap", c.prov.fallbackToSoftAp);
    pv.boolean("softap_when_unconfigured", c.prov.softApWhenUnconfigured);
    pv.integer("pairing_window_s", c.prov.pairingWindowS, 60, 3600);
  }
  {
    Reader m = top.child("mqtt");
    m.text("host", c.mqtt.host, sizeof(c.mqtt.host));
    m.integer("port", c.mqtt.port, 1, 65535);
    m.text("user", c.mqtt.user, sizeof(c.mqtt.user));
    m.text("password", c.mqtt.password, sizeof(c.mqtt.password));
    m.text("base_topic", c.mqtt.baseTopic, sizeof(c.mqtt.baseTopic));
    m.text("discovery_prefix", c.mqtt.discoveryPrefix, sizeof(c.mqtt.discoveryPrefix));
    m.integer("keepalive_s", c.mqtt.keepaliveS, 5, 3600);
    m.integer("position_report_ms", c.mqtt.positionReportMs, 200, 60000);
  }
  {
    Reader r = top.child("rf");
    // Before 1.2 there were up to two receivers (rx_pins in 1.0, rx_pin_1/2 in 1.1)
    // and a transmitter; the first receiver is the one that is kept.
    r.firstPin("rx_pins", c.rf.rxPin);
    r.integer("rx_pin_1", c.rf.rxPin, -1, 63);
    r.integer("rx_pin", c.rf.rxPin, -1, 63);
    r.integer("rx_glitch_us", c.rf.glitchUs, 0, 500);
    r.integer("press_end_ms", c.rf.pressEndMs, 100, 5000);
    Reader t = r.child("timing");
    uint32_t startByte = c.rf.timing.startByte;
    t.hex("start_byte", startByte, 2);
    c.rf.timing.startByte = static_cast<uint8_t>(startByte);
    t.integer("start_us", c.rf.timing.startUs, 100, aok::kMaxPulseUs);
    t.integer("start_gap_us", c.rf.timing.startGapUs, 50, aok::kMaxPulseUs);
    t.integer("short_us", c.rf.timing.shortUs, 50, aok::kMaxPulseUs);
    t.integer("long_us", c.rf.timing.longUs, 50, aok::kMaxPulseUs);
    t.integer("closing_us", c.rf.timing.closingUs, 50, aok::kMaxPulseUs);
    t.integer("silence_us", c.rf.timing.silenceUs, 1000, aok::kMaxPulseUs);
  }
  {
    Reader b = top.child("buttons");
    b.integer("debounce_ms", c.buttons.debounceMs, 5, 500);
    b.integer("long_press_ms", c.buttons.longPressMs, 300, 10000);
    b.boolean("long_press_all", c.buttons.longPressAll);
  }
  {
    Reader l = top.child("led");
    l.integer("pin", c.led.pin, -1, 63);
    l.integer("brightness", c.led.brightness, 0, 255);
  }

  if (top.has("shutters")) {
    JsonArrayConst arr = root["shutters"].as<JsonArrayConst>();
    if (arr.isNull()) {
      addLine(errors, "shutters must be a list");
    } else {
      // A shorter list leaves the remaining shutters unchanged.
      for (size_t i = 0; i < arr.size(); ++i) {
        if (i >= kMaxDevices || !c.shutters[i].present) {
          if (arr[i].size()) addLine(errors, String("shutters: there is no shutter ") + static_cast<unsigned>(i + 1));
          continue;
        }
        ShutterConfig& s = c.shutters[i];
        Reader o(arr[i].as<JsonObjectConst>(), shutterPath(static_cast<uint8_t>(i)), errors);
        o.text("name", s.name, sizeof(s.name));
        o.seconds("travel_up_s", s.travelUpMs, 1.0f, 600.0f);
        o.seconds("travel_down_s", s.travelDownMs, 1.0f, 600.0f);
        o.seconds("end_overrun_s", s.endOverrunMs, 0.0f, 60.0f);

        Reader rl = o.child("relay");
        rl.integer("up_pin", s.relay.upPin, -1, 63);
        rl.integer("down_pin", s.relay.downPin, -1, 63);
        // Before 1.2.3 one setting covered both relays.
        bool both = s.relay.upActiveHigh;
        if (rl.has("active_high")) {
          rl.boolean("active_high", both);
          s.relay.upActiveHigh = s.relay.downActiveHigh = both;
        }
        rl.boolean("up_active_high", s.relay.upActiveHigh);
        rl.boolean("down_active_high", s.relay.downActiveHigh);
        rl.integer("dead_time_ms", s.relay.deadTimeMs, 0, 10000);

        Reader btn = o.child("buttons");
        btn.integer("up", s.buttons.up, -1, 63);
        btn.integer("stop", s.buttons.stop, -1, 63);
        btn.integer("down", s.buttons.down, -1, 63);

        Reader rc = o.child("remote");
        rc.boolean("listen", s.rf.listen);
        rc.hex("remote_id", s.rf.remoteId, 6);
        uint32_t channel = s.rf.channel;
        rc.hex("channel", channel, 4);
        s.rf.channel = static_cast<uint16_t>(channel);
        rc.commandByte("up", s.rf.up);
        rc.commandByte("up_release", s.rf.upRelease);
        rc.commandByte("stop", s.rf.stop);
        rc.commandByte("stop_release", s.rf.stopRelease);
        rc.commandByte("down", s.rf.down);
        rc.commandByte("down_release", s.rf.downRelease);
      }
    }
  }

  if (top.has("lights")) {
    JsonArrayConst arr = root["lights"].as<JsonArrayConst>();
    if (arr.isNull()) {
      addLine(errors, "lights must be a list");
    } else {
      for (size_t i = 0; i < arr.size(); ++i) {
        if (i >= kMaxDevices || !c.lights[i].present) {
          if (arr[i].size()) addLine(errors, String("lights: there is no light ") + static_cast<unsigned>(i + 1));
          continue;
        }
        LightConfig& l = c.lights[i];
        Reader o(arr[i].as<JsonObjectConst>(), lightPath(static_cast<uint8_t>(i)), errors);
        o.text("name", l.name, sizeof(l.name));
        Reader rl = o.child("relay");
        rl.integer("pin", l.relayPin, -1, 63);
        rl.boolean("active_high", l.relayActiveHigh);
        o.integer("button", l.buttonPin, -1, 63);
      }
    }
  }
}

// ============================================================ validation

bool ConfigStore::validate(const AppConfig& c, String& errors, String& warnings) {
  const unsigned errorsBefore = errors.length();

  if (!c.device.name[0]) addLine(errors, "device.name must not be empty");
  if (!validHostname(c.device.hostname))
    addLine(errors, "device.hostname: use 1-31 lower-case letters, digits or '-' (not at the start or end)");
  const size_t apLen = strlen(c.wifi.apPassword);
  if (apLen != 0 && apLen < 8)
    addLine(errors, "wifi.ap_password must be empty (the device's own password) or at least 8 characters");
  if (!c.wifi.ssid[0]) addLine(warnings, "wifi.ssid is empty: pair the controller with the app (EZ or AP mode)");

  if (!c.mqtt.host[0]) addLine(warnings, "mqtt.host is empty: Home Assistant (MQTT) is not used");
  if (!validTopic(c.mqtt.baseTopic)) addLine(errors, "mqtt.base_topic must not be empty or contain + # space or a leading/trailing /");
  if (!validTopic(c.mqtt.discoveryPrefix)) addLine(errors, "mqtt.discovery_prefix is not a valid topic");

  const aok::Timing& t = c.rf.timing;
  if (t.shortUs >= t.longUs) addLine(errors, "rf.timing.short_us must be shorter than rf.timing.long_us");
  if (c.rf.pressEndMs * 1000UL <= 2UL * t.frameUs())
    addLine(warnings, "rf.press_end_ms is shorter than two frames: one key press may be seen twice");

  PinUsage pins(errors, warnings);
  pins.claimBoard(c);

  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const ShutterConfig& s = c.shutters[i];
    if (!s.present) continue;
    const String p = shutterPath(i);
    if (!s.name[0]) addLine(errors, p + ".name must not be empty");
    for (uint8_t k = 0; k < i; ++k)
      if (c.shutters[k].present && !strcmp(c.shutters[k].name, s.name)) addLine(warnings, p + ".name is the same as shutters[" + (k + 1) + "]");

    pins.claimShutter(s, p);
    if (s.endOverrunMs == 0)
      addLine(warnings, p + ".end_overrun_s is 0: the relays switch off exactly at the computed end, the shutter may stop short");

    if (s.rf.listen && remoteConfigured(s.rf)) {
      if (c.rf.rxPin == kNoPin) addLine(warnings, p + ".remote.listen is on but no receiver pin (rf.rx_pin) is set");
      for (uint8_t k = 0; k < i; ++k) {
        const RemoteCodes& o = c.shutters[k].rf;
        if (c.shutters[k].present && o.listen && remoteConfigured(o) && o.remoteId == s.rf.remoteId && o.channel == s.rf.channel)
          addLine(warnings, p + ".remote is the same remote as shutters[" + (k + 1) + "]: one press moves both");
      }
    }
  }

  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const LightConfig& l = c.lights[i];
    if (!l.present) continue;
    const String p = lightPath(i);
    if (!l.name[0]) addLine(errors, p + ".name must not be empty");
    for (uint8_t k = 0; k < i; ++k)
      if (c.lights[k].present && !strcmp(c.lights[k].name, l.name)) addLine(warnings, p + ".name is the same as lights[" + (k + 1) + "]");
    pins.claimLight(l, p);
  }

  return errors.length() == errorsBefore;
}

// ============================================================ storage

// Reads the stored text. False when there is none or it could not be read whole.
static bool readStored(std::unique_ptr<char[]>& buf, size_t& len, String& message) {
  Preferences prefs;
  len = 0;
  if (prefs.begin(kNamespace, true)) len = prefs.getBytesLength(kKey);
  if (len == 0) {
    prefs.end();
    SC_LOGI(kTag, "No stored configuration: using factory defaults");
    return false;
  }
  buf.reset(new (std::nothrow) char[len]);
  const bool ok = buf && prefs.getBytes(kKey, buf.get(), len) == len;
  prefs.end();
  if (!ok) {
    SC_LOGE(kTag, "The stored configuration could not be read");
    message = "The stored configuration could not be read; factory defaults are in use.";
  }
  return ok;
}

// This entry of the shutters list says how the relays are wired: every pin and polarity.
static bool describesRelays(JsonObjectConst shutter) {
  JsonObjectConst r = shutter["relay"];
  if (r["up_pin"].isNull() || r["down_pin"].isNull()) return false;
  return !r["active_high"].isNull() || (!r["up_active_high"].isNull() && !r["down_active_high"].isNull());
}

// The same for an entry of the lights list.
static bool describesRelay(JsonObjectConst light) {
  JsonObjectConst r = light["relay"];
  return !r["pin"].isNull() && !r["active_high"].isNull();
}

// The constructor pins that these settings were stored with.
static bool storedCodePins(JsonObjectConst shutter, uint8_t index, Relays& relays, Buttons& buttons) {
  JsonArrayConst p = shutter["code_pins"];
  if (p.isNull()) return WiringStore::pinsBefore34(index, relays, buttons);
  relays = Relays{p[0] | kNoPin, p[1] | kNoPin};
  buttons = Buttons{p[2] | kNoPin, p[3] | kNoPin, p[4] | kNoPin};
  return true;
}

// `loaded` has the stored settings on top of `base` (the constructors and the second copy
// of the wiring). Stored pins count only while the constructor is still the one they
// were stored with; otherwise the pins of `base` are used.
// known: gets the devices whose wiring the settings say. Returns the devices whose pins
// are not from these settings.
static DeviceMask adoptStoredPins(JsonObjectConst root, const AppConfig& base, AppConfig& loaded, DeviceMask baseKnown,
                                  DeviceMask& known) {
  DeviceMask other = 0;
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    ShutterConfig& s = loaded.shutters[i];
    if (!s.present) continue;
    const DeviceMask bit = DeviceMask{1} << i;
    JsonObjectConst o = root["shutters"][i];
    Relays relays;
    Buttons buttons;
    if (o.size() == 0 || !storedCodePins(o, i, relays, buttons)) {
      other |= bit;
      continue;
    }
    if (!(buttons == s.codeButtons)) {
      s.buttons = base.shutters[i].buttons;
      other |= bit;
    }
    if (!(relays == s.codeRelays)) {
      const RelayConfig& b = base.shutters[i].relay;
      s.relay.upPin = b.upPin;
      s.relay.downPin = b.downPin;
      if (baseKnown & bit) {
        s.relay.upActiveHigh = b.upActiveHigh;
        s.relay.downActiveHigh = b.downActiveHigh;
      } else {
        SC_LOGW(kTag, "Shutter %u has other relay pins in the sketch than before", i + 1);
      }
      other |= bit;
    } else if (describesRelays(o) && (o["wiring_known"] | (root["wiring_known"] | true))) {
      known |= bit;
    }
  }
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    LightConfig& l = loaded.lights[i];
    if (!l.present) continue;
    const DeviceMask bit = DeviceMask{1} << i;
    const LightConfig& b = base.lights[i];
    JsonObjectConst o = root["lights"][i];
    JsonArrayConst p = o["code_pins"];
    if (p.isNull()) {
      other |= bit;
      continue;
    }
    if ((p[1] | kNoPin) != l.codeButton.pin) {
      l.buttonPin = b.buttonPin;
      other |= bit;
    }
    if ((p[0] | kNoPin) != l.codeRelay.pin) {
      l.relayPin = b.relayPin;
      if (baseKnown & bit) l.relayActiveHigh = b.relayActiveHigh;
      else SC_LOGW(kTag, "Light %u has another relay pin in the sketch than before", i + 1);
      other |= bit;
    } else if (describesRelay(o) && (o["wiring_known"] | false)) {
      known |= bit;
    }
  }
  return other;
}

static void warnUnknownWiring(const AppConfig& cfg, DeviceMask known) {
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    if (known >> i & 1) continue;
    if (cfg.shutters[i].present)
      SC_LOGE(kTag, "Shutter %u: the wiring of its relays is not known, they stay off (serial: wiring)", i + 1);
    if (cfg.lights[i].present)
      SC_LOGE(kTag, "Light %u: the wiring of its relay is not known, it stays off (serial: wiring)", i + 1);
  }
}

bool ConfigStore::load(AppConfig& cfg) {
  makeDefaultConfig(cfg);
  lastLoadOk_ = false;
  loadMessages_ = "";
  // Below the settings: whatever happens to them, the wiring stays right.
  wiringKnown_ = WiringStore::load(cfg);
  const bool ok = loadStored(cfg);
  if (!ok) {
    // The pins of the constructors were not checked yet.
    String left;
    leaveOutConflicts(cfg, ~wiringKnown_, left);
    if (left.length()) {
      SC_LOGE(kTag, "%s", left.c_str());
      addLine(loadMessages_, left);
    }
  }
  wiringKnown_ &= presentDevices(cfg);
  if (ok && wiringKnown_) WiringStore::save(cfg, wiringKnown_);  // also the first start after an update
  warnUnknownWiring(cfg, wiringKnown_);
  return ok;
}

bool ConfigStore::loadStored(AppConfig& cfg) {
  std::unique_ptr<char[]> buf;
  size_t len;
  if (!readStored(buf, len, loadMessages_)) return false;
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, buf.get(), len);
  if (err) {
    SC_LOGE(kTag, "Stored configuration is corrupt (%s): using factory defaults", err.c_str());
    loadMessages_ = "Stored configuration was corrupt; factory defaults are in use.";
    return false;
  }
  // Settings of a device that the sketch does not have any more.
  for (const bool light : {false, true}) {
    JsonArray list = doc[light ? "lights" : "shutters"];
    for (size_t i = 0; i < list.size(); ++i) {
      const bool present = i < kMaxDevices && (light ? cfg.lights[i].present : cfg.shutters[i].present);
      if (present || list[i].size() == 0) continue;
      SC_LOGW(kTag, "%s %u is not in the sketch any more: its settings are not used", light ? "Light" : "Shutter",
              static_cast<unsigned>(i + 1));
      list[i].to<JsonObject>();
    }
  }

  // On the heap: the stack of the main loop is small.
  std::unique_ptr<AppConfig> loaded(new (std::nothrow) AppConfig(cfg));
  if (!loaded) {
    loadMessages_ = "Out of memory while reading the stored configuration; factory defaults are in use.";
    return false;
  }
  String errors, warnings, left;
  fromJson(doc.as<JsonObjectConst>(), *loaded, errors);
  DeviceMask known = wiringKnown_;
  const DeviceMask other = adoptStoredPins(doc.as<JsonObjectConst>(), cfg, *loaded, wiringKnown_, known);
  leaveOutConflicts(*loaded, other, left);
  validate(*loaded, errors, warnings);
  if (errors.length() == 0) {
    cfg = *loaded;
    wiringKnown_ = known;
    lastLoadOk_ = left.length() == 0;
    loadMessages_ = left;
    if (left.length()) SC_LOGE(kTag, "%s", left.c_str());
    if (warnings.length()) {
      SC_LOGW(kTag, "Configuration warnings:\n%s", warnings.c_str());
      addLine(loadMessages_, warnings);
    }
    return true;
  }

  // Keep the controller reachable: keep the network settings, reset the hardware
  // part. The wiring comes from its own copy, or from these settings when that
  // part of them is complete and valid.
  SC_LOGE(kTag, "Stored configuration is invalid:\n%s", errors.c_str());
  const DeviceMask described = known & ~wiringKnown_;
  std::unique_ptr<AppConfig> next(new (std::nothrow) AppConfig(cfg));
  if (next && described && errors.indexOf(".relay.") < 0) {
    WiringStore::copy(*loaded, *next, described, wiringKnown_ == 0);
    String e, w;
    if (validate(*next, e, w)) {
      cfg = *next;
      wiringKnown_ = known;
      WiringStore::save(cfg, wiringKnown_);
    }
  }
  leaveOutConflicts(cfg, ~wiringKnown_, left = "");
  if (next) {
    *next = cfg;
    next->device = loaded->device;
    next->device.resetPin = cfg.device.resetPin;
    next->wifi = loaded->wifi;
    next->mqtt = loaded->mqtt;
    String e, w;
    if (validate(*next, e, w)) {
      cfg = *next;
      SC_LOGW(kTag, "Using the stored network settings with factory hardware settings");
    }
  }
  loadMessages_ = String("Stored configuration was invalid, hardware settings were reset:\n") + errors;
  if (left.length()) {
    SC_LOGE(kTag, "%s", left.c_str());
    addLine(loadMessages_, left);
  }
  return false;
}

bool ConfigStore::saveJson(const AppConfig& cfg) {
  JsonDocument doc;
  toJson(cfg, doc.to<JsonObject>(), false);
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const ShutterConfig& s = cfg.shutters[i];
    if (!s.present) continue;
    JsonObject o = doc["shutters"][i];
    o["wiring_known"] = wiringKnown(i);
    JsonArray p = o["code_pins"].to<JsonArray>();
    for (int8_t pin : {s.codeRelays.up, s.codeRelays.down, s.codeButtons.up, s.codeButtons.stop, s.codeButtons.down}) p.add(pin);
  }
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const LightConfig& l = cfg.lights[i];
    if (!l.present) continue;
    JsonObject o = doc["lights"][i];
    o["wiring_known"] = wiringKnown(i);
    JsonArray p = o["code_pins"].to<JsonArray>();
    p.add(l.codeRelay.pin);
    p.add(l.codeButton.pin);
  }
  doc["wiring_known"] = (presentShutters(cfg) & ~wiringKnown_) == 0;  // what firmware 3.3 reads
  String text;
  serializeJson(doc, text);
  // Out of memory leaves parts out: never store that over good settings.
  if (doc.overflowed() || text.length() < 2 || text.length() != measureJson(doc)) {
    SC_LOGE(kTag, "Out of memory: the configuration was not saved");
    return false;
  }

  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) {
    SC_LOGE(kTag, "Cannot open NVS for writing");
    return false;
  }
  const size_t written = prefs.putBytes(kKey, text.c_str(), text.length());
  prefs.end();
  if (written != text.length()) {
    SC_LOGE(kTag, "Saving the configuration failed");
    return false;
  }
  SC_LOGI(kTag, "Configuration saved (%u bytes)", static_cast<unsigned>(text.length()));
  return true;
}

bool ConfigStore::save(const AppConfig& cfg) {
  if (!saveJson(cfg)) return false;
  // Second: after a power cut in between, the next start repairs the copy.
  if (wiringKnown_) WiringStore::save(cfg, wiringKnown_);
  ++revision_;
  return true;
}

bool ConfigStore::confirmWiring(const AppConfig& cfg) { return saveConfirmed(cfg, presentDevices(cfg)); }

// Saves cfg, and from now on the wiring of these devices counts as known.
bool ConfigStore::saveConfirmed(const AppConfig& cfg, DeviceMask known) {
  const DeviceMask before = wiringKnown_;
  wiringKnown_ = known;
  if (save(cfg)) return true;
  wiringKnown_ = before;
  return false;
}

void ConfigStore::erase() {
  Preferences prefs;
  if (prefs.begin(kNamespace, false)) {
    prefs.clear();
    prefs.end();
  }
  SC_LOGW(kTag, "Stored configuration erased (pins and relay polarity are kept)");
}

void ConfigStore::copyLiveSettings(const AppConfig& from, AppConfig& to) {
  to.device.logLevel = from.device.logLevel;
  to.led.brightness = from.led.brightness;
  to.buttons = from.buttons;
  to.mqtt.positionReportMs = from.mqtt.positionReportMs;
  to.prov = from.prov;  // read live by the provisioning state machine
  memcpy(to.device.name, from.device.name, sizeof(to.device.name));  // names: the app renames without a restart
  for (uint8_t i = 0; i < kMaxDevices; ++i) {
    const ShutterConfig& f = from.shutters[i];
    ShutterConfig& t = to.shutters[i];
    t.travelUpMs = f.travelUpMs;
    t.travelDownMs = f.travelDownMs;
    t.endOverrunMs = f.endOverrunMs;
    t.relay.deadTimeMs = f.relay.deadTimeMs;
    t.rf = f.rf;  // remote codes are read live by the receiver
    memcpy(t.name, f.name, sizeof(t.name));
    memcpy(to.lights[i].name, from.lights[i].name, sizeof(to.lights[i].name));
  }
}

bool ConfigStore::restartNeeded(const AppConfig& before, const AppConfig& after) {
  // Take `before`, apply every change that works live; whatever still differs
  // from `after` needs a restart (pins, drivers, network...).
  std::unique_ptr<AppConfig> probe(new (std::nothrow) AppConfig(before));
  if (!probe) return true;
  copyLiveSettings(after, *probe);
  JsonDocument a, b;
  toJson(*probe, a.to<JsonObject>(), false);
  toJson(after, b.to<JsonObject>(), false);
  String sa, sb;
  serializeJson(a, sa);
  serializeJson(b, sb);
  return sa != sb;
}

bool ConfigStore::applyPatch(AppConfig& cfg, JsonVariantConst patch, String& errors, String& warnings) {
  if (!patch.is<JsonObjectConst>()) {
    addLine(errors, "the configuration must be a JSON object");
    return false;
  }
  JsonDocument doc;
  toJson(cfg, doc.to<JsonObject>(), false);
  mergeInto(doc.as<JsonVariant>(), patch);

  std::unique_ptr<AppConfig> next(new (std::nothrow) AppConfig(cfg));
  if (!next) {
    addLine(errors, "out of memory");
    return false;
  }
  fromJson(doc.as<JsonObjectConst>(), *next, errors);
  if (errors.length()) return false;
  if (!validate(*next, errors, warnings)) return false;
  if (doc.overflowed()) {
    addLine(errors, "out of memory");
    return false;
  }
  // A patch with the pins and polarity of a device's relays says how it is wired.
  DeviceMask known = wiringKnown_;
  for (uint8_t i = 0; i < kMaxDevices; ++i)
    if ((next->shutters[i].present && describesRelays(patch["shutters"][i])) ||
        (next->lights[i].present && describesRelay(patch["lights"][i])))
      known |= DeviceMask{1} << i;
  if (!saveConfirmed(*next, known)) {
    addLine(errors, "could not write the configuration to flash");
    return false;
  }
  cfg = *next;
  return true;
}

}  // namespace sc
