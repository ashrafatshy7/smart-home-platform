#pragma once
// The server this build belongs to. Always https: there is no way to use the
// cloud without encryption and without checking the server's certificate.

#include "../core/Build.h"

#if SC_PRODUCTION

namespace sc {
// Your own domain. It is part of every device you sell, so it must stay yours.
constexpr const char* kApiUrl = "https://api.example.com";
// Certificates from the public authorities (the same list browsers use).
constexpr const char* kServerCa = nullptr;

namespace detail {
constexpr bool contains(const char* s, const char* part) {
  for (; *s; ++s) {
    const char *a = s, *b = part;
    while (*b && *a == *b) ++a, ++b;
    if (!*b) return true;
  }
  return false;
}
constexpr bool https(const char* s) {
  const char* p = "https://";
  while (*p && *s == *p) ++s, ++p;
  return !*p;
}
}  // namespace detail
static_assert(!detail::contains(kApiUrl, "example.com"), "Production build: set kApiUrl in src/cloud/CloudServer.h to your own server");
static_assert(detail::https(kApiUrl), "kApiUrl must start with https://");
}  // namespace sc

#elif __has_include("DevServer.h")
#include "DevServer.h"  // this computer's address and certificate authority
#else
#error "Development build: run 'npm run setup' in the server folder first. It creates src/cloud/DevServer.h"
#endif
