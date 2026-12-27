// Runtime memory monitor for the ESP32-C6 shutter controller. DIAGNOSTIC ONLY.
//
// This file is not part of the product firmware. It lives outside
// smart_home_controller/ and is added to a *copy* of the sketch by make_diag.sh.
// It does not change, call or include anything from the application: it starts
// from the Arduino core's weak hook initVariant() (runs before setup()) and only
// reads counters. Every line starts with "DIAG" so it can be filtered.
//
// Its own cost: one task with a 3.5 KB stack (created from the heap).

#include <Arduino.h>
#include <WiFi.h>
#include <esp_core_dump.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

constexpr uint32_t kCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr uint32_t kSampleMs = 100;    // short dips of the largest block are seen too
constexpr uint32_t kReportMs = 10000;
constexpr uint32_t kTasksEvery = 6;    // task stacks once a minute

volatile uint32_t gAllocFails = 0;
volatile uint32_t gLastFailSize = 0;
uint32_t gHeapAtInit = 0;

void onAllocFailed(size_t size, uint32_t, const char*) {
  gAllocFails = gAllocFails + 1;
  gLastFailSize = size;
}

const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "POWERON";
    case ESP_RST_SW: return "SW";
    case ESP_RST_PANIC: return "PANIC";
    case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_WDT: return "WDT";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_USB: return "USB";
    default: return "OTHER";
  }
}

void printStatic() {
  uint32_t phys = 0, header = 0, id = 0;
  const esp_err_t e1 = esp_flash_get_physical_size(nullptr, &phys);
  const esp_err_t e2 = esp_flash_get_size(nullptr, &header);
  esp_flash_read_id(nullptr, &id);
  Serial.printf("DIAG flash physical=%lu (%d) configured=%lu (%d) jedec=0x%06lx\n", (unsigned long)phys, e1,
                (unsigned long)header, e2, (unsigned long)id);
  Serial.printf("DIAG chip=%s rev=%d reset=%s idf=%s\n", ESP.getChipModel(), ESP.getChipRevision(), resetReason(),
                esp_get_idf_version());
  Serial.printf("DIAG heap total=%u free_before_setup=%lu\n", (unsigned)heap_caps_get_total_size(kCaps),
                (unsigned long)gHeapAtInit);
  const esp_partition_t* run = esp_ota_get_running_partition();
  const uint32_t used = ESP.getSketchSize();
  Serial.printf("DIAG running=%s image=%lu\n", run ? run->label : "?", (unsigned long)used);
  for (esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, nullptr); it;
       it = esp_partition_next(it)) {
    const esp_partition_t* p = esp_partition_get(it);
    if (p->type == ESP_PARTITION_TYPE_APP)
      Serial.printf("DIAG part %-15s 0x%06lx size=%lu free_with_this_image=%ld\n", p->label, (unsigned long)p->address,
                    (unsigned long)p->size, (long)p->size - (long)used);
    else
      Serial.printf("DIAG part %-15s 0x%06lx size=%lu\n", p->label, (unsigned long)p->address, (unsigned long)p->size);
  }
}

void printTasks() {
  static TaskStatus_t t[32];
  const UBaseType_t n = uxTaskGetSystemState(t, 32, nullptr);
  for (UBaseType_t i = 0; i < n; ++i)
    Serial.printf("DIAG task %-16s prio=%u stack_min_free=%lu\n", t[i].pcTaskName, (unsigned)t[i].uxCurrentPriority,
                  (unsigned long)t[i].usStackHighWaterMark);
}

void diagTask(void*) {
  vTaskDelay(pdMS_TO_TICKS(3000));  // after the application has opened the serial port
  printStatic();
  uint32_t reports = 0, lastReport = 0;
  uint32_t minLargest = UINT32_MAX;
  for (;;) {
    const uint32_t largest = heap_caps_get_largest_free_block(kCaps);
    if (largest < minLargest) minLargest = largest;
    const uint32_t now = millis();
    if (now - lastReport >= kReportMs) {
      lastReport = now;
      const uint32_t free = heap_caps_get_free_size(kCaps);
      Serial.printf("DIAG t=%lus free=%lu min_free=%lu largest=%lu min_largest=%lu frag=%lu%% wifi=%d alloc_fail=%lu/%lu\n",
                    (unsigned long)(now / 1000), (unsigned long)free,
                    (unsigned long)heap_caps_get_minimum_free_size(kCaps), (unsigned long)largest,
                    (unsigned long)minLargest, (unsigned long)(free ? 100 - (100ULL * largest) / free : 0),
                    (int)WiFi.status(), (unsigned long)gAllocFails, (unsigned long)gLastFailSize);
      if (++reports % kTasksEvery == 0) printTasks();
    }
    vTaskDelay(pdMS_TO_TICKS(kSampleMs));
  }
}

}  // namespace

// Overrides the core's empty weak function; called at the end of initArduino().
extern "C" void initVariant() {
  gHeapAtInit = heap_caps_get_free_size(kCaps);
  heap_caps_register_failed_alloc_callback(onAllocFailed);
  xTaskCreate(diagTask, "diag", 3584, nullptr, 1, nullptr);
}
