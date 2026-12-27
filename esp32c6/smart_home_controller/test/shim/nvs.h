#pragma once
// NVS stand-in with two partitions and switchable errors (migration_test.cpp).
#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_NVS_NOT_FOUND 0x1102
#define ESP_ERR_NVS_NO_FREE_PAGES 0x110d
#define ESP_ERR_NVS_NEW_VERSION_FOUND 0x1110
inline const char* esp_err_to_name(esp_err_t) { return "error"; }

typedef enum {
  NVS_TYPE_U8 = 1, NVS_TYPE_I8 = 0x11, NVS_TYPE_U16 = 2, NVS_TYPE_I16 = 0x12, NVS_TYPE_U32 = 4, NVS_TYPE_I32 = 0x14,
  NVS_TYPE_U64 = 8, NVS_TYPE_I64 = 0x18, NVS_TYPE_STR = 0x21, NVS_TYPE_BLOB = 0x42, NVS_TYPE_ANY = 0xff
} nvs_type_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;
struct nvs_entry_info_t { char namespace_name[16]; char key[16]; nvs_type_t type; };

struct NvsValue { nvs_type_t type; std::vector<uint8_t> data; };
using NvsSpace = std::map<std::string, NvsValue>;
struct FakeNvs {
  std::map<std::string, NvsSpace> part[2];  // 0 = current, 1 = legacy
  esp_err_t initError = ESP_OK;  // of the legacy partition
  int scanFailsAt = -1;          // entry number at which the scan breaks off
  std::string failKey;           // writing this key fails...
  int failCount = 0;             // ...this many times
  bool erased = false;
};
extern FakeNvs gNvs;

struct NvsHandle { NvsSpace* s; };
typedef NvsHandle* nvs_handle_t;
struct NvsIterator { std::vector<nvs_entry_info_t> list; size_t at; };
typedef NvsIterator* nvs_iterator_t;

inline esp_err_t nvs_open(const char* ns, nvs_open_mode_t m, nvs_handle_t* h) {
  if (m == NVS_READONLY && !gNvs.part[0].count(ns)) return ESP_ERR_NVS_NOT_FOUND;
  *h = new NvsHandle{&gNvs.part[0][ns]};
  return ESP_OK;
}
inline esp_err_t nvs_open_from_partition(const char*, const char* ns, nvs_open_mode_t, nvs_handle_t* h) {
  *h = new NvsHandle{&gNvs.part[1][ns]};
  return ESP_OK;
}
inline void nvs_close(nvs_handle_t h) { delete h; }
inline esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
inline esp_err_t nvs_find_key(nvs_handle_t h, const char* k, nvs_type_t* t) {
  auto it = h->s->find(k);
  if (it == h->s->end()) return ESP_ERR_NVS_NOT_FOUND;
  *t = it->second.type;
  return ESP_OK;
}
inline esp_err_t fakeSet(nvs_handle_t h, const char* k, nvs_type_t t, const void* p, size_t n) {
  if (gNvs.failKey == k && gNvs.failCount > 0) return --gNvs.failCount, ESP_FAIL;
  auto b = static_cast<const uint8_t*>(p);
  (*h->s)[k] = NvsValue{t, {b, b + n}};
  return ESP_OK;
}
inline esp_err_t fakeGet(nvs_handle_t h, const char* k, nvs_type_t t, void* p, size_t* n) {
  auto it = h->s->find(k);
  if (it == h->s->end() || it->second.type != t) return ESP_ERR_NVS_NOT_FOUND;
  *n = it->second.data.size();
  if (p) memcpy(p, it->second.data.data(), *n);
  return ESP_OK;
}
#define FAKE_INT(N, T, E)                                                                             \
  inline esp_err_t nvs_get_##N(nvs_handle_t h, const char* k, T* v) { size_t n; return fakeGet(h, k, E, v, &n); } \
  inline esp_err_t nvs_set_##N(nvs_handle_t h, const char* k, T v) { return fakeSet(h, k, E, &v, sizeof(v)); }
FAKE_INT(u8, uint8_t, NVS_TYPE_U8) FAKE_INT(i8, int8_t, NVS_TYPE_I8)
FAKE_INT(u16, uint16_t, NVS_TYPE_U16) FAKE_INT(i16, int16_t, NVS_TYPE_I16)
FAKE_INT(u32, uint32_t, NVS_TYPE_U32) FAKE_INT(i32, int32_t, NVS_TYPE_I32)
FAKE_INT(u64, uint64_t, NVS_TYPE_U64) FAKE_INT(i64, int64_t, NVS_TYPE_I64)
#undef FAKE_INT
inline esp_err_t nvs_get_str(nvs_handle_t h, const char* k, char* v, size_t* n) { return fakeGet(h, k, NVS_TYPE_STR, v, n); }
inline esp_err_t nvs_set_str(nvs_handle_t h, const char* k, const char* v) { return fakeSet(h, k, NVS_TYPE_STR, v, strlen(v) + 1); }
inline esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) { return fakeGet(h, k, NVS_TYPE_BLOB, v, n); }
inline esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) { return fakeSet(h, k, NVS_TYPE_BLOB, v, n); }

inline esp_err_t nvsStep(nvs_iterator_t* it) {
  if (static_cast<int>((*it)->at) == gNvs.scanFailsAt) return ESP_FAIL;
  return (*it)->at < (*it)->list.size() ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
inline esp_err_t nvs_entry_find(const char*, const char*, nvs_type_t, nvs_iterator_t* it) {
  *it = new NvsIterator{{}, 0};
  for (auto& ns : gNvs.part[1])
    for (auto& kv : ns.second) {
      nvs_entry_info_t i = {};
      strncpy(i.namespace_name, ns.first.c_str(), 15);
      strncpy(i.key, kv.first.c_str(), 15);
      i.type = kv.second.type;
      (*it)->list.push_back(i);
    }
  return nvsStep(it);
}
inline esp_err_t nvs_entry_next(nvs_iterator_t* it) { ++(*it)->at; return nvsStep(it); }
inline esp_err_t nvs_entry_info(nvs_iterator_t it, nvs_entry_info_t* i) { *i = it->list[it->at]; return ESP_OK; }
inline void nvs_release_iterator(nvs_iterator_t it) { delete it; }
