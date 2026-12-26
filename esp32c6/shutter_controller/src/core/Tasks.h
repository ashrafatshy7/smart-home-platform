#pragma once
// Priorities of our tasks. The chip has one core.
//
// An encrypted connection needs seconds of calculation. With both on the same
// priority, a log of 2026-12-26 shows everything else standing still for about 5.6 s
// after joining the network. The main loop drives the relays, the STOP buttons and
// the answers to the app, so it is above. It sleeps in every pass, so the
// calculations still get nearly all of the processor. PriorityGuard.h keeps it so.

#include <freertos/FreeRTOS.h>

namespace sc {
constexpr UBaseType_t kMainLoopPriority = 3;  // the web server's task (5) is above it
constexpr UBaseType_t kTlsPriority = 1;
}  // namespace sc
