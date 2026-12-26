#pragma once
#include "nvs.h"
struct esp_partition_t { size_t size; };
enum { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY };
inline const esp_partition_t* esp_partition_find_first(int, int, const char*) { static esp_partition_t p{4096}; return &p; }
inline esp_err_t esp_partition_erase_range(const esp_partition_t*, size_t, size_t) { gNvs.part[1].clear(); gNvs.erased = true; return ESP_OK; }
