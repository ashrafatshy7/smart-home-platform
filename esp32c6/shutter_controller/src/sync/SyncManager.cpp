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

const char* motionName(ChannelMotion m) {
  return m == ChannelMotion::Opening ? "opening" : m == ChannelMotion::Closing ? "closing" : "idle";
}
}  // namespace

void SyncManager::begin(const AppConfig& cfg, MqttService& mqtt, DeviceModel& model, const char* deviceId) {
  cfg_ = &cfg;
  mqtt_ = &mqtt;
  model_ = &model;
  deviceId_ = deviceId;

  // One flash write per start: revisions of this boot are all above the last one's.
  uint32_t boot = 0;
  Preferences prefs;
  if (prefs.begin(kNamespace, false)) {
    boot = prefs.getUInt(kBootKey, 0) + 1;
    prefs.putUInt(kBootKey, boot);
    prefs.end();
  } else {
    SC_LOGE(kTag, "Cannot open NVS: state revisions restart at 0");
  }
  rev_.begin(boot);
  rev_.bump();
  const uint8_t n = model.channelCount() < kMaxChannels ? model.channelCount() : kMaxChannels;
  for (uint8_t i = 0; i < n; ++i) {
    ChannelState st;
    if (model.channel(i, st)) seen_[i] = st.revision;
  }
  SC_LOGI(kTag, "Boot %lu, state revision %llu", static_cast<unsigned long>(boot),
          static_cast<unsigned long long>(rev_.value()));
}

void SyncManager::saveBoot() {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return;
  prefs.putUInt(kBootKey, rev_.boot());
  prefs.end();
}

CloudSync SyncManager::cloudSync() const {
  return cloudSyncOf(mqtt_ && mqtt_->configured(), mqtt_ && mqtt_->connected(), rev_.value(), ackedRev_);
}

void SyncManager::loop(uint32_t nowMs) {
  // Every visible channel change is one new revision.
  bool moving = false;
  const uint8_t n = model_->channelCount() < kMaxChannels ? model_->channelCount() : kMaxChannels;
  for (uint8_t i = 0; i < n; ++i) {
    ChannelState st;
    if (!model_->channel(i, st)) continue;
    moving |= st.motion != ChannelMotion::Idle;
    if (st.revision == seen_[i]) continue;
    seen_[i] = st.revision;
    if (rev_.bump()) saveBoot();
    dirty_ = true;
  }

  if (!mqtt_->configured()) return;
  int id;
  while (mqtt_->takeAck(id))
    if (id == publishedMsgId_ && publishedRev_ > ackedRev_) ackedRev_ = publishedRev_;

  const bool connected = mqtt_->connected();
  if (connected && !wasConnected_) dirty_ = true;  // (re)connected: send the latest complete state
  wasConnected_ = connected;
  if (!connected || !dirty_) {
    moving_ = moving;
    return;
  }
  // While something moves, the position goes out at most every position_report_ms.
  if (moving && moving_ && elapsedMs(nowMs, lastPublishMs_) < cfg_->mqtt.positionReportMs) return;
  if (publishState()) {
    dirty_ = false;
    lastPublishMs_ = nowMs;
    moving_ = moving;
  }
}

bool SyncManager::publishState() {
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
    c["cap"] = toString(st.capability);
    if (st.capability == Capability::Cover) {
      c["state"] = st.stateName;
      c["position"] = static_cast<int>(st.position + 0.5f);
      c["estimated"] = st.positionEstimated;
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
  snprintf(topic, sizeof(topic), "%s/state", cfg_->mqtt.baseTopic);
  const int id = mqtt_->publishId(topic, payload.c_str(), true, 1);
  if (id < 0) return false;  // outbox full or disconnected: tried again next pass
  publishedMsgId_ = id;
  publishedRev_ = rev_.value();
  return true;
}

}  // namespace sc
