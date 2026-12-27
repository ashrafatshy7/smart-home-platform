#pragma once
// Keeps the tasks that calculate for encrypted connections at their low priority.
//
// FreeRTOS lends a task that holds a lock the priority of a task that waits for it,
// and takes it back only when the task has released ALL its locks. The MQTT client
// holds a lock of its own during the whole connection attempt. So one short wait of
// the Wi-Fi task for a network lock left the MQTT task on priority 23 for all of the
// TLS calculations: measured on 2026-12-26, relays, buttons and remote stood still for
// 5.6 s at every connection to the cloud, after a start and after a lost connection.
//
// A small task above all of them looks every 10 ms and gives such a task its own
// priority back. A lock that is really waited for lends it again for that moment.

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace sc {
namespace PriorityGuard {
// Called by the calculating task itself; again for the same task does nothing.
void watchThisTask();
// Before a watched task ends.
void forgetThisTask();
}  // namespace PriorityGuard
}  // namespace sc
