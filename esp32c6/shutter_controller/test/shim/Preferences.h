#pragma once
// In-memory NVS stand-in for the host tests.
#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

class Preferences {
 public:
  bool begin(const char* ns, bool readOnly = false) { ns_ = ns; (void)readOnly; return true; }
  void end() {}
  bool clear() { store()[ns_].clear(); return true; }
  bool isKey(const char* key) { return store()[ns_].count(key) != 0; }
  bool remove(const char* key) { return !failWrites() && store()[ns_].erase(key) != 0; }
  size_t getBytesLength(const char* key) { auto& m = store()[ns_]; auto it = m.find(key); return it == m.end() ? 0 : it->second.size(); }
  size_t getBytes(const char* key, void* buf, size_t len) {
    auto& v = store()[ns_][key];
    const size_t n = v.size() < len ? v.size() : len;
    memcpy(buf, v.data(), n);
    return n;
  }
  size_t putBytes(const char* key, const void* buf, size_t len) {
    if (failWrites()) return 0;
    auto p = static_cast<const uint8_t*>(buf);
    store()[ns_][key].assign(p, p + len);
    return len;
  }
  float getFloat(const char* key, float dflt) {
    float v = dflt;
    if (getBytesLength(key) == sizeof(v)) getBytes(key, &v, sizeof(v));
    return v;
  }
  size_t putFloat(const char* key, float v) { return putBytes(key, &v, sizeof(v)); }
  static bool& failWrites() { static bool f = false; return f; }
  static std::map<std::string, std::map<std::string, std::vector<uint8_t>>>& store() {
    static std::map<std::string, std::map<std::string, std::vector<uint8_t>>> s;
    return s;
  }

 private:
  std::string ns_;
};
