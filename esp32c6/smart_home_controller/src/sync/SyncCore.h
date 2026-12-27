#pragma once
// Pure C++ (host-tested) building blocks of the cloud (MQTT) synchronization:
//
//  * Backoff        exponential reconnect delays with jitter, so many devices in
//                   one home (or many homes after a broker restart) do not
//                   reconnect in lock-step.
//  * RecentIds      duplicate command protection: a command carrying an id that
//                   was already executed in the last few minutes is ignored
//                   (MQTT QoS 1 may deliver a message twice; a client may retry).
//  * StateRevision  a revision number that only grows, also across restarts:
//                   (boot counter << 24) | changes in this boot. A consumer keeps
//                   the state with the highest revision and drops older ones, so
//                   an outdated copy can never overwrite a newer device state.

#include <stddef.h>
#include <stdint.h>

namespace sc {

class Backoff {
 public:
  Backoff(uint32_t baseMs, uint32_t maxMs) : baseMs_(baseMs), maxMs_(maxMs) {}
  // Delay before the next attempt, from a random 32-bit value: "equal jitter",
  // i.e. half of the exponential step plus a random part of the other half.
  uint32_t next(uint32_t random32);
  void reset() { attempts_ = 0; }
  uint32_t attempts() const { return attempts_; }

 private:
  uint32_t baseMs_;
  uint32_t maxMs_;
  uint32_t attempts_ = 0;
};

class RecentIds {
 public:
  static constexpr size_t kCapacity = 16;
  static constexpr size_t kMaxLen = 36;  // a UUID
  static constexpr uint32_t kWindowMs = 10UL * 60UL * 1000UL;

  // True when `id` was recorded within the window (a duplicate). Otherwise
  // records it (replacing the oldest entry when full) and returns false.
  // Empty or too long ids are never duplicates and are not recorded.
  bool seen(const char* id, uint32_t nowMs);
  void clear();

 private:
  struct Entry {
    char id[kMaxLen + 1];
    uint32_t atMs;
    bool used;
  };
  Entry entries_[kCapacity] = {};
  size_t next_ = 0;
};

class StateRevision {
 public:
  static constexpr uint32_t kSeqBits = 24;
  static constexpr uint32_t kSeqMax = (1UL << kSeqBits) - 1;

  // bootCount comes from flash and is incremented once per start (one write per boot).
  void begin(uint32_t bootCount) {
    boot_ = bootCount;
    seq_ = 0;
  }
  // Call for every meaningful state change. Returns true when the boot counter
  // had to be advanced (the sequence ran out): the caller should persist it.
  bool bump();
  uint64_t value() const { return (static_cast<uint64_t>(boot_) << kSeqBits) | seq_; }
  uint32_t boot() const { return boot_; }

 private:
  uint32_t boot_ = 0;
  uint32_t seq_ = 0;
};

// What the cloud (MQTT broker) knows about this device's state.
enum class CloudSync : uint8_t {
  Off = 0,           // no MQTT broker configured
  Synced = 1,        // the broker acknowledged the latest state
  Pending = 2,       // the latest state has not been acknowledged yet
  Disconnected = 3,  // broker unreachable; it already has the latest state
};
const char* toString(CloudSync s);

// The sync status from what is known: configured, connected, and whether the
// latest revision was acknowledged by the broker.
CloudSync cloudSyncOf(bool configured, bool connected, uint64_t latestRev, uint64_t ackedRev);

}  // namespace sc
