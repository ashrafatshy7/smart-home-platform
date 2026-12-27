#pragma once
#include "esp_partition.h"
#include "nvs.h"
inline esp_err_t nvs_flash_init_partition_ptr(const esp_partition_t*) { return gNvs.initError; }
inline esp_err_t nvs_flash_deinit_partition(const char*) { return ESP_OK; }
