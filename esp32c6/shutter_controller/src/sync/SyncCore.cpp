#include "SyncCore.h"

#include <string.h>

namespace sc {

uint32_t Backoff::next(uint32_t random32) {
  uint64_t step = baseMs_;
  for (uint32_t i = 0; i < attempts_ && step < maxMs_; ++i) step <<= 1;
  if (step > maxMs_) step = maxMs_;
  if (attempts_ < 32) ++attempts_;
  const uint32_t half = static_cast<uint32_t>(step / 2);
  return half + (half ? random32 % (half + 1) : 0);
}

bool RecentIds::seen(const char* id, uint32_t nowMs) {
  if (!id || !id[0]) return false;
  const size_t len = strlen(id);
  if (len > kMaxLen) return false;
  for (const Entry& e : entries_) {
    if (!e.used) continue;
    const uint32_t age = nowMs - e.atMs;  // wrap-safe
    if (age < kWindowMs && strcmp(e.id, id) == 0) return true;
  }
  Entry& e = entries_[next_];
  memcpy(e.id, id, len + 1);
  e.atMs = nowMs;
  e.used = true;
  next_ = (next_ + 1) % kCapacity;
  return false;
}

void RecentIds::clear() {
  memset(entries_, 0, sizeof(entries_));
  next_ = 0;
}

bool StateRevision::bump() {
  if (seq_ < kSeqMax) {
    ++seq_;
    return false;
  }
  ++boot_;
  seq_ = 1;
  return true;
}

const char* toString(CloudSync s) {
  switch (s) {
    case CloudSync::Off: return "off";
    case CloudSync::Synced: return "synced";
    case CloudSync::Pending: return "pending";
    case CloudSync::Disconnected: return "disconnected";
  }
  return "?";
}

CloudSync cloudSyncOf(bool configured, bool connected, uint64_t latestRev, uint64_t ackedRev) {
  if (!configured) return CloudSync::Off;
  if (ackedRev >= latestRev) return connected ? CloudSync::Synced : CloudSync::Disconnected;
  return CloudSync::Pending;
}

}  // namespace sc
