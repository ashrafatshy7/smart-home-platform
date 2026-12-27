#pragma once
// The address of your Express server, one for each build. The MQTT address comes
// from the server. Always https: there is no way to use the cloud without
// encryption and without checking the server's certificate.

#include "../core/Build.h"

namespace sc {
#if SC_PRODUCTION
// Your own domain. It is part of every device you sell, so it must stay yours.
constexpr const char* kApiUrl = "";
#else
// Empty: the cloud is off, everything else works.
constexpr const char* kApiUrl = "https://ashrafatshy.duckdns.org/smarthome";
#endif

constexpr bool isHttps(const char* s) {
  const char* p = "https://";
  while (*p && *s == *p) ++s, ++p;
  return !*p && *s;
}
constexpr bool kHasServer = isHttps(kApiUrl);
static_assert(kHasServer || !*kApiUrl, "kApiUrl in src/cloud/CloudServer.h must start with https://");
static_assert(kHasServer || !SC_PRODUCTION, "Production build: write your server's address in src/cloud/CloudServer.h");
}  // namespace sc
