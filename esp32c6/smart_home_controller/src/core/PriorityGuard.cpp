#include "PriorityGuard.h"

#include <atomic>

#include "Log.h"
#include "Tasks.h"

namespace sc {
namespace {
constexpr const char* kTag = "app";
constexpr UBaseType_t kGuardPriority = configMAX_PRIORITIES - 1;
constexpr uint32_t kPeriodMs = 10;
constexpr uint32_t kStackBytes = 2048;
constexpr int kSlots = 4;  // two MQTT clients, joining an account, one spare

std::atomic<TaskHandle_t> gTasks[kSlots];
std::atomic<bool> gRunning{false};

void guard(void*) {
  TaskHandle_t raised[kSlots] = {};  // seen above the main loop in the pass before
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(kPeriodMs));
    for (int i = 0; i < kSlots; ++i) {
      // Nothing can end the task between here and the calls below: this task is above
      // it and does not wait, and the chip has one core.
      const TaskHandle_t t = gTasks[i].load();
      const UBaseType_t now = t ? uxTaskPriorityGet(t) : 0;
      if (now < kMainLoopPriority) {
        raised[i] = nullptr;
      } else if (raised[i] != t) {
        raised[i] = t;  // a lent priority is normally over in much less than one pass
      } else {
        // Setting a lower priority is only noted while the present one is a lent one.
        // Made its own first, it can be lowered.
        vTaskPrioritySet(t, now);
        vTaskPrioritySet(t, kTlsPriority);
        raised[i] = nullptr;
      }
    }
  }
}
}  // namespace

void PriorityGuard::watchThisTask() {
  const TaskHandle_t me = xTaskGetCurrentTaskHandle();
  for (auto& slot : gTasks)
    if (slot.load() == me) return;
  bool stored = false;
  for (auto& slot : gTasks) {
    TaskHandle_t empty = nullptr;
    if ((stored = slot.compare_exchange_strong(empty, me))) break;
  }
  if (!stored) SC_LOGE(kTag, "Too many tasks for the priority guard");
  if (!gRunning.exchange(true) && xTaskCreate(guard, "prio_guard", kStackBytes, nullptr, kGuardPriority, nullptr) != pdPASS) {
    gRunning.store(false);
    SC_LOGE(kTag, "No priority guard: buttons may wait while a connection is made");
  }
}

void PriorityGuard::forgetThisTask() {
  const TaskHandle_t me = xTaskGetCurrentTaskHandle();
  for (auto& slot : gTasks) {
    TaskHandle_t expected = me;
    slot.compare_exchange_strong(expected, nullptr);
  }
}

}  // namespace sc
