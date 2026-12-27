#pragma once
#include <Arduino.h>
typedef int gpio_num_t;
inline int gpio_set_level(gpio_num_t pin, uint32_t v) { gPin[pin] = static_cast<int>(v); return 0; }
