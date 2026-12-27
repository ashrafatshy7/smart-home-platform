#pragma once
// What this board is made for. Only the parts that are 1 are compiled and uploaded; of a
// part that is 0 the firmware has no code, no settings and no commands.
//
//   SC_SHUTTERS   roller shutters: Shutter lines in smart_home_controller.ino
//   SC_REMOTES    the 433 MHz receiver that hears the original remotes of the shutters;
//                 only together with SC_SHUTTERS. With 0 its GPIO (2) is free
//   SC_LIGHTS     lights: Light lines in smart_home_controller.ino
//
// Wi-Fi, the app, the cloud, Home Assistant, the pairing buttons and updates are always there.
// A Shutter or Light line of a part that is 0 does not compile ("does not name a type").

#ifndef SC_SHUTTERS
#define SC_SHUTTERS 1
#endif
#ifndef SC_REMOTES
#define SC_REMOTES 1
#endif
#ifndef SC_LIGHTS
#define SC_LIGHTS 1
#endif

#if SC_REMOTES && !SC_SHUTTERS
#error "Features.h: SC_REMOTES needs SC_SHUTTERS, the remotes move shutters"
#endif
#if !SC_SHUTTERS && !SC_LIGHTS
#error "Features.h: choose at least one of SC_SHUTTERS and SC_LIGHTS"
#endif
