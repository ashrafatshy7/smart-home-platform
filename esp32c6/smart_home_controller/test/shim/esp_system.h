#pragma once
#include "esp_mac.h"
typedef void (*shutdown_handler_t)(void);
int esp_register_shutdown_handler(shutdown_handler_t h);
