#include "CloudProtocol.h"

#include <stdio.h>
#include <string.h>

#include "../core/Sha256.h"

namespace sc {
namespace cloud {
namespace {

bool copy(JsonVariantConst v, char* out, size_t cap) {
  const char* s = v.as<const char*>();
  if (!s || !s[0] || strlen(s) >= cap) return false;
  memcpy(out, s, strlen(s) + 1);
  return true;
}

// Only a plain code like "already_owned" is passed on to the app.
bool isCode(const char* s) {
  if (!s || !s[0] || strlen(s) >= kErrorLen) return false;
  for (; *s; ++s)
    if (!((*s >= 'a' && *s <= 'z') || *s == '_')) return false;
  return true;
}

}  // namespace

bool isToken(const char* s) {
  const size_t n = s ? strlen(s) : 0;
  if (n < 20 || n > 100) return false;
  for (; *s; ++s) {
    const char c = *s;
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_')) return false;
  }
  return true;
}

void keyHashHex(const uint8_t key[32], char* out) {
  char hex[65];
  bytesToHex(key, 32, hex);
  uint8_t h[32];
  Sha256::hash(hex, 64, h);  // of the text, which is what the server receives
  memset(hex, 0, sizeof(hex));
  bytesToHex(h, 32, out);
}

void bindRequest(JsonObject out, const char* deviceId, const uint8_t key[32], const char* token, const char* name,
                 const char* type, uint8_t channels, const char* firmware) {
  char hex[65];
  bytesToHex(key, 32, hex);
  out["deviceId"] = deviceId;
  out["deviceKey"] = hex;  // copied, not kept as a pointer
  out["bindToken"] = token;
  out["name"] = name;
  out["type"] = type;
  out["channels"] = channels;
  out["firmware"] = firmware;
  memset(hex, 0, sizeof(hex));
}

bool bindResponse(int status, const char* body, const char* deviceId, CloudAccount& out, char error[kErrorLen]) {
  memset(&out, 0, sizeof(out));
  error[0] = '\0';
  JsonDocument doc;
  const bool json = body && !deserializeJson(doc, body) && doc.is<JsonObject>();
  if (status != 201) {
    const char* e = json ? doc["error"].as<const char*>() : nullptr;
    if (isCode(e)) snprintf(error, kErrorLen, "%s", e);
    else snprintf(error, kErrorLen, "http_%d", status);
    return false;
  }
  JsonObjectConst m = doc["mqtt"];
  char expected[sizeof(out.baseTopic)];
  snprintf(expected, sizeof(expected), "devices/%s", deviceId);
  const bool ok = json && copy(m["url"], out.url, sizeof(out.url)) && !strncmp(out.url, "mqtts://", 8) &&
                  copy(m["username"], out.user, sizeof(out.user)) && !strcmp(out.user, deviceId) &&
                  copy(m["password"], out.password, sizeof(out.password)) &&
                  copy(m["baseTopic"], out.baseTopic, sizeof(out.baseTopic)) && !strcmp(out.baseTopic, expected);
  if (!ok) {
    memset(&out, 0, sizeof(out));
    snprintf(error, kErrorLen, "bad_answer");
  }
  return ok;
}

}  // namespace cloud
}  // namespace sc
