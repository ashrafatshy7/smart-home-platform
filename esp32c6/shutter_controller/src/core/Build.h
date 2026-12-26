#pragma once
// The one switch between the two builds:
//
//   0  development   talks to the server on your own computer; Home Assistant
//                    and firmware upload over the network are available
//   1  production    for devices that are sold: talks only to the production
//                    server, no Home Assistant, no network upload
//
// Change it here, or with arduino-cli:
//   --build-property "compiler.cpp.extra_flags=-DSC_PRODUCTION=1"
#ifndef SC_PRODUCTION
#define SC_PRODUCTION 0
#endif

#define SC_HOME_ASSISTANT (!SC_PRODUCTION)

namespace sc {
constexpr const char* kBuildName = SC_PRODUCTION ? "production" : "development";
}
