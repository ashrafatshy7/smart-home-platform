#pragma once
// One-shot timers of the simulated board; the test decides when they fire.
#include <stdint.h>

struct FakeTimer {
  void (*callback)(void*);
  void* arg;
  bool running;
  uint64_t atUs;
};
typedef FakeTimer* esp_timer_handle_t;
struct esp_timer_create_args_t {
  void (*callback)(void*);
  void* arg;
  int dispatch_method;
  const char* name;
  bool skip_unhandled_events;
};
int esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* out);
int esp_timer_start_once(esp_timer_handle_t t, uint64_t us);
int esp_timer_stop(esp_timer_handle_t t);
