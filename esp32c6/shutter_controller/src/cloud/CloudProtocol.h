#pragma once
// What the device and the server say to each other when the device joins an
// account (POST /v1/bind, see server/README.md). Host-tested.

#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>

namespace sc {

// The device's own access to the MQTT broker, given by the server.
struct CloudAccount {
  char url[128];  // mqtts://host:port
  char user[24];
  char password[64];
  char baseTopic[40];
  bool valid() const { return url[0] && user[0] && password[0] && baseTopic[0]; }
};

namespace cloud {

constexpr size_t kErrorLen = 32;

// A one-time token as the server makes them (base64url).
bool isToken(const char* s);

// out: at least 65 bytes. The server only knows this hash of the device's key.
void keyHashHex(const uint8_t key[32], char* out);

void bindRequest(JsonObject out, const char* deviceId, const uint8_t key[32], const char* token, const char* name,
                 const char* type, uint8_t channels, const char* firmware);

// True when the device was accepted and `out` is complete and safe to use.
// Otherwise `error` holds the server's reason, e.g. "already_owned".
bool bindResponse(int status, const char* body, const char* deviceId, CloudAccount& out, char error[kErrorLen]);

}  // namespace cloud
}  // namespace sc
