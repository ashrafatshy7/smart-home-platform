#include "SyncManager.h"

#include <ArduinoJson.h>
#include <Preferences.h>

#include "../core/Log.h"
#include "../core/Version.h"

namespace sc {
namespace {
constexpr const char* kTag = "sync";
constexpr const char* kNamespace = "sc_sys";
constexpr const char* kBootKey = "boot";
constexpr uint32_t kBootRetryMs = 60000;

const char* motionName(ChannelMotion m) {
  return m == ChannelMotion::Opening ? "opening" : m == ChannelMotion::Closing ? "closing" : "idle";
}
}  // namespace

void SyncManager::begin(const AppConfig& cfg, DeviceModel& model, const char* deviceId) {
  cfg_ = &cfg;
  model_ = &model;
  deviceId_ = deviceId;

  // One flash write per start: revisions of this boot are all above the last one's.
  uint32_t boot = 0;
  Preferences prefs;
  if (prefs.begin(kNamespace, false)) {
    boot = prefs.getUInt(kBootKey, 0) + 1;
    prefs.end();
  } else {
    SC_LOGE(kTag, "Cannot open NVS: state revisions restart at 0");
  }
  rev_.begin(boot);
  saveBoot();
  rev_.bump();
  const uint8_t n = model.channelCount() < kMaxChannels ? model.channelCount() : kMaxChannels;
  for (uint8_t i = 0; i < n; ++i) {
    ChannelState st;
    if (model.channel(i, st)) seen_[i] = st.revision;
  }
  namesSeen_ = namesHash();
  SC_LOGI(kTag, "Boot %lu, state revision %llu", static_cast<unsigned long>(boot),
          static_cast<unsigned long long>(rev_.value()));
}

// FNV-1a over the shutter names: notices a rename, whoever made it.
uint32_t SyncManager::namesHash() const {
  uint32_t h = 2166136261u;
  for (const ShutterConfig& s : cfg_->shutters)
    for (const char* p = s.name;; ++p) {
      h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
      if (!*p) break;
    }
  return h;
}

void SyncManager::saveBoot() {
  Preferences prefs;
  bootSaved_ = prefs.begin(kNamespace, false) && prefs.putUInt(kBootKey, rev_.boot()) == sizeof(uint32_t);
  prefs.end();
  if (bootSaved_) return;
  // Without it the next start would count from the same number, and the server
  // would take its new states for old ones.
  SC_LOGE(kTag, "Saving the boot counter failed, trying again in a minute");
  bootRetryAtMs_ = millis() + kBootRetryMs;
}

void SyncManager::addLink(MqttService& mqtt, const char* baseTopic) {
  if (linkCount_ >= kMaxLinks) return;
  Link& l = links_[linkCount_++];
  l = Link{};
  l.mqtt = &mqtt;
  l.baseTopic = baseTopic;
  l.dirty = true;
  l.publishedMsgId = -1;
}

CloudSync SyncManager::cloudSync() const {
  for (uint8_t i = 0; i < linkCount_; ++i) {
    const Link& l = links_[i];
    if (l.mqtt->configured()) return cloudSyncOf(true, l.mqtt->connected(), rev_.value(), l.ackedRev);
  }
  return CloudSync::Off;
}

void SyncManager::loop(uint32_t nowMs) {
  if (!bootSaved_ && timeReached(nowMs, bootRetryAtMs_)) saveBoot();
  // Every visible channel change is one new revision.
  bool moving = false;
  const uint32_t names = namesHash();
  if (names != namesSeen_) {
    namesSeen_ = names;
    if (rev_.bump()) saveBoot();
    for (uint8_t k = 0; k < linkCount_; ++k) links_[k].dirty = true;
  }
  const uint8_t n = model_->channelCount() < kMaxChannels ? model_->channelCount() : kMaxChannels;
  for (uint8_t i = 0; i < n; ++i) {
    ChannelState st;
    if (!model_->channel(i, st)) continue;
    moving |= st.motion != ChannelMotion::Idle;
    if (st.revision == seen_[i]) continue;
    seen_[i] = st.revision;
    if (rev_.bump()) saveBoot();
    for (uint8_t k = 0; k < linkCount_; ++k) links_[k].dirty = true;
  }
  for (uint8_t k = 0; k < linkCount_; ++k) serve(links_[k], moving, nowMs);
}

void SyncManager::serve(Link& l, bool moving, uint32_t nowMs) {
  if (!l.mqtt->configured()) return;
  int id;
  while (l.mqtt->takeAck(id))
    if (id == l.publishedMsgId && l.publishedRev > l.ackedRev) l.ackedRev = l.publishedRev;

  const bool connected = l.mqtt->connected();
  if (connected && !l.wasConnected) l.dirty = true;  // (re)connected: send the latest complete state
  l.wasConnected = connected;
  if (!connected || !l.dirty) {
    l.moving = moving;
    return;
  }
  // While something moves, the position goes out at most every position_report_ms.
  if (moving && l.moving && elapsedMs(nowMs, l.lastPublishMs) < cfg_->mqtt.positionReportMs) return;
  if (publishState(l)) {
    l.dirty = false;
    l.lastPublishMs = nowMs;
    l.moving = moving;
  }
}

bool SyncManager::publishState(Link& l) {
  JsonDocument doc;
  doc["rev"] = rev_.value();
  doc["device"] = deviceId_;
  doc["type"] = model_->deviceType();
  doc["fw"] = kFirmwareVersion;
  JsonArray chans = doc["channels"].to<JsonArray>();
  const uint8_t n = model_->channelCount() < kMaxChannels ? model_->channelCount() : kMaxChannels;
  for (uint8_t i = 0; i < n; ++i) {
    ChannelState st;
    if (!model_->channel(i, st)) continue;
    JsonObject c = chans.add<JsonObject>();
    c["ch"] = i + 1;
    if (i < kShutterCount) c["name"] = cfg_->shutters[i].name;
    c["cap"] = toString(st.capability);
    if (st.capability == Capability::Cover) {
      c["state"] = st.stateName;
      c["position"] = static_cast<int>(st.position + 0.5f);
      c["estimated"] = st.positionEstimated;
      c["positionKnown"] = st.positionKnown;
      c["motion"] = motionName(st.motion);
      if (st.hasTarget) c["target"] = static_cast<int>(st.target + 0.5f);
    } else {
      c["on"] = st.on;
    }
    c["source"] = toString(st.lastSource);
  }
  String payload;
  serializeJson(doc, payload);
  char topic[96];
  snprintf(topic, sizeof(topic), "%s/state", l.baseTopic);
  const int id = l.mqtt->publishId(topic, payload.c_str(), true, 1);
  if (id < 0) return false;  // outbox full or disconnected: tried again next pass
  l.publishedMsgId = id;
  l.publishedRev = rev_.value();
  return true;
}

}  // namespace sc
