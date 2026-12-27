// Host tests: joining an account (CloudProtocol) and shutter commands as JSON.
//
// With arguments it plays the device against a real server, see server/README.md:
//   cloud_test request <deviceId> <token>          prints the body of POST /v1/bind
//   cloud_test response <deviceId> <status>        reads the answer, prints url user password baseTopic
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "../src/cloud/CloudProtocol.h"
#include "../src/shutter/JsonCommand.h"

using namespace sc;

static int failures = 0;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAILED line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static const char* kId = "C6-A3F2B8CA";
static const uint8_t kKey[32] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
                                 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
                                 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f};

static std::string request(const char* deviceId, const char* token) {
  JsonDocument doc;
  cloud::bindRequest(doc.to<JsonObject>(), deviceId, kKey, token, "Salon \"1\"", "smart_home", 2, "3.2.0");
  std::string s;
  serializeJson(doc, s);
  return s;
}

static void testRequest() {
  JsonDocument d;
  CHECK(!deserializeJson(d, request(kId, "abcdefghijklmnopqrstuvwxyz0123456789-_ABCDE")));
  CHECK(d["deviceId"] == kId);
  CHECK(d["deviceKey"] == "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  CHECK(d["bindToken"] == "abcdefghijklmnopqrstuvwxyz0123456789-_ABCDE");
  CHECK(d["name"] == "Salon \"1\"");
  CHECK(d["channels"] == 2);
  char hash[65];
  cloud::keyHashHex(kKey, hash);
  // printf 000102...1e1f | sha256sum
  CHECK(!strcmp(hash, "6c86c6aac5fb24bcf5d9939cb7d7d5645ce39418f449e03b262dd4fa14b4b92b"));
}

static void testToken() {
  CHECK(cloud::isToken("abcdefghijklmnopqrstuvwxyz0123456789-_ABCDE"));
  CHECK(!cloud::isToken(nullptr));
  CHECK(!cloud::isToken(""));
  CHECK(!cloud::isToken("tooshort"));
  CHECK(!cloud::isToken("abcdefghijklmnopqrstuvwxyz\",\"x\":\"y"));
  CHECK(!cloud::isToken(std::string(101, 'a').c_str()));
}

static std::string answer(const char* url, const char* user, const char* password, const char* base) {
  return std::string("{\"mqtt\":{\"url\":\"") + url + "\",\"clientId\":\"" + user + "\",\"username\":\"" + user +
         "\",\"password\":\"" + password + "\",\"baseTopic\":\"" + base + "\"}}";
}

static void testResponse() {
  CloudAccount a;
  char err[cloud::kErrorLen];
  const std::string good = answer("mqtts://192.0.2.1:8883", kId, "secret-password", "devices/C6-A3F2B8CA");
  CHECK(cloud::bindResponse(201, good.c_str(), kId, a, err));
  CHECK(a.valid() && !err[0]);
  CHECK(!strcmp(a.url, "mqtts://192.0.2.1:8883") && !strcmp(a.user, kId) && !strcmp(a.password, "secret-password"));

  // Never an unencrypted broker, and never somebody else's name or topics.
  const std::string bad[] = {
      answer("mqtt://192.0.2.1:1883", kId, "p", "devices/C6-A3F2B8CA"),
      answer("mqtts://x:8883", "C6-00000000", "p", "devices/C6-A3F2B8CA"),
      answer("mqtts://x:8883", kId, "p", "devices/C6-00000000"),
      answer("mqtts://x:8883", kId, "p", "devices/#"),
      answer("mqtts://x:8883", kId, "", "devices/C6-A3F2B8CA"),
      answer((std::string("mqtts://") + std::string(200, 'x')).c_str(), kId, "p", "devices/C6-A3F2B8CA"),
      answer("mqtts://x:8883", kId, std::string(64, 'p').c_str(), "devices/C6-A3F2B8CA"),
      "{}", "[]", "null", "", "<html>", "{\"mqtt\":5}",
  };
  for (const std::string& b : bad) {
    CHECK(!cloud::bindResponse(201, b.c_str(), kId, a, err));
    CHECK(!a.valid() && !a.password[0]);
    CHECK(!strcmp(err, "bad_answer"));
  }
  CHECK(!cloud::bindResponse(409, "{\"error\":\"already_owned\"}", kId, a, err) && !strcmp(err, "already_owned"));
  CHECK(!cloud::bindResponse(502, "<html>Bad gateway</html>", kId, a, err) && !strcmp(err, "http_502"));
  CHECK(!cloud::bindResponse(400, "{\"error\":\"<script>\"}", kId, a, err) && !strcmp(err, "http_400"));
  CHECK(!cloud::bindResponse(200, good.c_str(), kId, a, err) && !a.valid());
  CHECK(!cloud::bindResponse(0, nullptr, kId, a, err) && !strcmp(err, "http_0"));
}

static void testCommand() {
  JsonCommand c;
  CHECK(parseJsonCommand("{\"action\":\"open\",\"id\":\"3b9f8a52-1111-4222-8333-944445555666\"}", c));
  CHECK(c.action == DeviceAction::Open && !strcmp(c.id, "3b9f8a52-1111-4222-8333-944445555666"));
  CHECK(parseJsonCommand("{\"action\":\"position\",\"position\":40}", c));
  CHECK(c.action == DeviceAction::SetPosition && fabsf(c.position - 40) < 0.01f && !c.id[0]);
  CHECK(parseJsonCommand("{\"action\":\"position\",\"position\":0}", c) && c.position == 0);
  CHECK(parseJsonCommand("{\"action\":\"stop\"}", c) && c.action == DeviceAction::Stop);
  CHECK(parseJsonCommand("{\"action\":\"on\",\"id\":\"a\"}", c) && c.action == DeviceAction::On && !strcmp(c.id, "a"));
  CHECK(parseJsonCommand("{\"action\":\"off\"}", c) && c.action == DeviceAction::Off);
  for (const char* bad : {"", "open", "[]", "{\"action\":\"toggle\"}", "{\"on\":true}", "{}", "{\"action\":\"restart\"}", "{\"action\":\"position\"}",
                          "{\"action\":\"position\",\"position\":101}", "{\"action\":\"position\",\"position\":-1}",
                          "{\"action\":\"position\",\"position\":\"x\"}", "{\"action\":5}"})
    CHECK(!parseJsonCommand(bad, c));
  // An id that is too long is not used, instead of being cut.
  CHECK(parseJsonCommand("{\"action\":\"open\",\"id\":\"0123456789012345678901234567890123456789\"}", c) && !c.id[0]);
}

static void testExpired() {
  // Waited in the queue for a blocked main loop: movements are dropped, STOP never.
  CHECK(!expired(DeviceAction::Open, 1000, 1000 + kMaxCommandAgeMs));
  CHECK(expired(DeviceAction::Open, 1000, 1001 + kMaxCommandAgeMs));
  CHECK(expired(DeviceAction::SetPosition, 0xFFFFFFF0u, 6000));
  CHECK(expired(DeviceAction::On, 1000, 1001 + kMaxCommandAgeMs));
  CHECK(!expired(DeviceAction::Stop, 1000, 1000 + 3600000));
  CHECK(!expired(DeviceAction::Close, 1002, 1000));  // arrived in this very pass
  JsonCommand c;
  CHECK(!parseJsonCommand("{\"action\":\"position\",\"position\":NaN}", c));
}

int main(int argc, char** argv) {
  if (argc == 4 && !strcmp(argv[1], "request")) return puts(request(argv[2], argv[3]).c_str()) < 0;
  if (argc == 4 && !strcmp(argv[1], "response")) {
    char body[2048] = {};
    if (!fread(body, 1, sizeof(body) - 1, stdin)) return 2;
    CloudAccount a;
    char err[cloud::kErrorLen];
    if (!cloud::bindResponse(atoi(argv[3]), body, argv[2], a, err)) return printf("%s\n", err), 1;
    return printf("%s %s %s %s\n", a.url, a.user, a.password, a.baseTopic) < 0;
  }
  testToken();
  testRequest();
  testResponse();
  testCommand();
  testExpired();
  if (failures) return printf("%d check(s) failed\n", failures), 1;
  puts("cloud: all tests passed");
  return 0;
}
