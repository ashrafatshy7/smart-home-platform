#include "Device.h"

#include <stdlib.h>
#include <string.h>

#include "../core/Log.h"

namespace sc {
namespace {
constexpr const char* kTag = "device";
}

// Plain pointers: they are ready before the first constructor runs, whatever file it is in.
Device* Device::first_ = nullptr;
Device* Device::refused_ = nullptr;

Device::Device(uint8_t number) : number_(number) {
  // At the end of the list: the constructors run in the order of the lines.
  Device** at = number < 1 || number > kMaxDevices || find(number) ? &refused_ : &first_;
  while (*at) at = &(*at)->next_;
  *at = this;
}

Device::~Device() { leave(); }

void Device::leave() {
  for (Device** list : {&first_, &refused_}) {
    for (Device** at = list; *at; at = &(*at)->next_) {
      if (*at != this) continue;
      *at = next_;
      next_ = nullptr;
      return;
    }
  }
}

Device* Device::find(int number) {
  for (Device* d = first_; d; d = d->next_)
    if (d->number_ == number) return d;
  return nullptr;
}

Device* Device::ofTopic(const char* topic, const char*& rest) {
  for (const Capability c : {
#if SC_SHUTTERS
           Capability::Cover,
#endif
#if SC_LIGHTS
           Capability::OnOff,
#endif
       }) {
    const char* name = topicOf(c);
    const size_t n = strlen(name);
    if (strncmp(topic, name, n) != 0 || topic[n] < '1' || topic[n] > '9') continue;
    char* end = nullptr;
    const unsigned long number = strtoul(topic + n, &end, 10);
    if (*end != '/' || number > kMaxDevices) return nullptr;
    rest = end + 1;
    Device* d = find(static_cast<int>(number));
    return d && d->capability() == c ? d : nullptr;
  }
  return nullptr;
}

uint8_t Device::highestNumber() {
  uint8_t n = 0;
  for (const Device* d = first_; d; d = d->next_)
    if (d->number_ > n) n = d->number_;
  return n;
}

bool Device::beginAll(const Context& ctx) {
  bool ok = true;
  for (const Device* d = refused_; d; d = d->next_) {
    SC_LOGE(kTag, "A device with the number %u is not used: the numbers are 1 to %u, each of them once", d->number_,
            kMaxDevices);
    ok = false;
  }
  if (!first_) SC_LOGW(kTag, "No devices: add them in smart_home_controller.ino");
  for (Device* d = first_; d;) {
    Device* next = d->next_;  // d may leave the list
    ok &= d->begin(ctx);
    d = next;
  }
  return ok;
}

void Device::loopAll(uint32_t nowMs) {
  for (Device* d = first_; d; d = d->next_) d->loop(nowMs);
}

void Device::haltAll(const char* why) {
  for (Device* d = first_; d; d = d->next_) d->halt(why);
}

void Device::releaseAll() {
  for (Device* d = first_; d; d = d->next_) d->release();
}

void Device::eraseAllSaved() {
  for (Device* d = first_; d; d = d->next_) d->eraseSaved();
}

}  // namespace sc
