#include "NvsMigration.h"

#include <Arduino.h>
#include <esp_partition.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <string.h>

#include "Log.h"

namespace sc {
namespace {
constexpr const char* kTag = "storage";
constexpr const char* kLegacyLabel = "nvs_legacy";
constexpr const char* kMetaNamespace = "sc_sys";
constexpr const char* kMigratedKey = "migrated";

bool copyEntry(nvs_handle_t src, nvs_handle_t dst, const nvs_entry_info_t& info) {
  const char* k = info.key;
  esp_err_t err = ESP_FAIL;
  switch (info.type) {
#define COPY_INT(T, GET, SET) \
  {                           \
    T v;                      \
    err = GET(src, k, &v);    \
    if (err == ESP_OK) err = SET(dst, k, v); \
    break;                    \
  }
    case NVS_TYPE_U8: COPY_INT(uint8_t, nvs_get_u8, nvs_set_u8)
    case NVS_TYPE_I8: COPY_INT(int8_t, nvs_get_i8, nvs_set_i8)
    case NVS_TYPE_U16: COPY_INT(uint16_t, nvs_get_u16, nvs_set_u16)
    case NVS_TYPE_I16: COPY_INT(int16_t, nvs_get_i16, nvs_set_i16)
    case NVS_TYPE_U32: COPY_INT(uint32_t, nvs_get_u32, nvs_set_u32)
    case NVS_TYPE_I32: COPY_INT(int32_t, nvs_get_i32, nvs_set_i32)
    case NVS_TYPE_U64: COPY_INT(uint64_t, nvs_get_u64, nvs_set_u64)
    case NVS_TYPE_I64: COPY_INT(int64_t, nvs_get_i64, nvs_set_i64)
#undef COPY_INT
    case NVS_TYPE_STR: {
      size_t len = 0;
      err = nvs_get_str(src, k, nullptr, &len);
      if (err != ESP_OK) break;
      char* buf = static_cast<char*>(malloc(len));
      if (!buf) return false;
      err = nvs_get_str(src, k, buf, &len);
      if (err == ESP_OK) err = nvs_set_str(dst, k, buf);
      memset(buf, 0, len);  // may be a secret (settings JSON holds the Wi-Fi password)
      free(buf);
      break;
    }
    case NVS_TYPE_BLOB: {
      size_t len = 0;
      err = nvs_get_blob(src, k, nullptr, &len);
      if (err != ESP_OK) break;
      uint8_t* buf = static_cast<uint8_t*>(malloc(len ? len : 1));
      if (!buf) return false;
      err = nvs_get_blob(src, k, buf, &len);
      if (err == ESP_OK) err = nvs_set_blob(dst, k, buf, len);
      memset(buf, 0, len);
      free(buf);
      break;
    }
    default:
      return true;  // unknown type: nothing we stored
  }
  if (err != ESP_OK) SC_LOGE(kTag, "Copying %s/%s failed (%s)", info.namespace_name, k, esp_err_to_name(err));
  return err == ESP_OK;
}

bool alreadyMigrated() {
  nvs_handle_t h;
  if (nvs_open(kMetaNamespace, NVS_READONLY, &h) != ESP_OK) return false;
  uint8_t v = 0;
  const bool done = nvs_get_u8(h, kMigratedKey, &v) == ESP_OK && v == 1;
  nvs_close(h);
  return done;
}

bool markMigrated() {
  nvs_handle_t h;
  if (nvs_open(kMetaNamespace, NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t err = nvs_set_u8(h, kMigratedKey, 1);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err == ESP_OK;
}

}  // namespace

void NvsMigration::run() {
  if (alreadyMigrated()) return;

  const esp_partition_t* legacy =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kLegacyLabel);
  if (!legacy) {
    markMigrated();  // a partition table without a legacy area: nothing to move
    return;
  }
  esp_err_t err = nvs_flash_init_partition_ptr(legacy);
  if (err != ESP_OK && err != ESP_ERR_NVS_NO_FREE_PAGES && err != ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // The flash or the memory failed, which says nothing about the data.
    SC_LOGE(kTag, "The firmware 2.x data cannot be read (%s); trying again on the next start", esp_err_to_name(err));
    return;
  }
  if (err != ESP_OK) {
    // Not NVS data: nothing to move.
    SC_LOGI(kTag, "No data from firmware 2.x to move (%s)", esp_err_to_name(err));
    markMigrated();
    return;
  }

  unsigned copied = 0, failed = 0, kept = 0;
  nvs_iterator_t it = nullptr;
  esp_err_t r = nvs_entry_find(kLegacyLabel, nullptr, NVS_TYPE_ANY, &it);
  for (; r == ESP_OK; r = nvs_entry_next(&it)) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    // The Wi-Fi driver's own records: the network lives in our settings.
    if (!strncmp(info.namespace_name, "nvs.net80211", sizeof(info.namespace_name))) continue;
    nvs_handle_t src, dst;
    if (nvs_open_from_partition(kLegacyLabel, info.namespace_name, NVS_READONLY, &src) != ESP_OK) {
      ++failed;
      continue;
    }
    if (nvs_open(info.namespace_name, NVS_READWRITE, &dst) != ESP_OK) {
      nvs_close(src);
      ++failed;
      continue;
    }
    // After a start that failed half-way: what is here already may be newer.
    nvs_type_t type;
    if (nvs_find_key(dst, info.key, &type) == ESP_OK) ++kept;
    else if ((copyEntry(src, dst, info) || copyEntry(src, dst, info)) && nvs_commit(dst) == ESP_OK) ++copied;
    else ++failed;
    nvs_close(dst);
    nvs_close(src);
  }
  nvs_release_iterator(it);
  if (r != ESP_ERR_NVS_NOT_FOUND) ++failed;  // the list ended with an error, not at its end
  nvs_flash_deinit_partition(kLegacyLabel);

  if (failed) {
    // Keep the legacy area: the next start tries again, and nothing is lost.
    SC_LOGE(kTag, "Moving the 2.x data: %u copied, %u failed; will retry on the next start", copied, failed);
    return;
  }
  if (!markMigrated()) {
    SC_LOGE(kTag, "Moving the 2.x data: could not write the marker");
    return;
  }
  if (kept) {
    SC_LOGW(kTag, "Moved %u entries from firmware 2.x, %u were there already; the old area is kept", copied, kept);
    return;
  }
  // The data is safe in the new partition: erase the old copy (it held the setup code and the Wi-Fi password).
  err = esp_partition_erase_range(legacy, 0, legacy->size);
  SC_LOGW(kTag, "Moved %u entries from firmware 2.x to the new storage%s", copied,
          err == ESP_OK ? "" : " (erasing the old area failed)");
}

}  // namespace sc
