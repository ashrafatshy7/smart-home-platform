// Host test: the cloud (MQTT) synchronization building blocks: backoff with
// jitter, duplicate command protection, state revisions, sync status.

#include <stdio.h>
#include <string.h>

#include "../src/device/Channel.h"
#include "../src/sync/SyncCore.h"

using namespace sc;

static int gFailures = 0;
#define CHECK(cond)                                            \
  do {                                                         \
    if (!(cond)) {                                             \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                             \
    }                                                          \
  } while (0)

static void testBackoff() {
  Backoff b(1000, 120000);
  // With random = 0 the delay is the lower bound (half the step), with random =
  // max the upper bound (the full step).
  CHECK(b.next(0) == 500);
  CHECK(b.next(0) == 1000);
  CHECK(b.next(0) == 2000);
  CHECK(b.attempts() == 3);
  b.reset();
  CHECK(b.next(0xFFFFFFFF) <= 1000);
  CHECK(b.next(0xFFFFFFFF) <= 2000);
  for (int i = 0; i < 40; ++i) {
    const uint32_t v = b.next(static_cast<uint32_t>(i) * 2654435761u);
    CHECK(v >= 60000 || i < 6);  // reaches the cap, never below half of it
    CHECK(v <= 120000);
  }
  CHECK(b.attempts() == 32);  // capped: no overflow however long the outage
  b.reset();
  CHECK(b.attempts() == 0);
  // Jitter spreads devices: different random values give different delays.
  Backoff x(1000, 120000), y(1000, 120000);
  for (int i = 0; i < 5; ++i) {
    x.next(1);
    y.next(1);
  }
  CHECK(x.next(12345) != y.next(54321));
}

static void testRecentIds() {
  RecentIds r;
  CHECK(!r.seen("a1", 1000));
  CHECK(r.seen("a1", 2000));               // duplicate
  CHECK(!r.seen("a2", 2000));
  CHECK(!r.seen("a1", 1000 + RecentIds::kWindowMs + 1));  // expired -> new
  CHECK(!r.seen("", 3000));                // no id: never a duplicate
  CHECK(!r.seen("", 3000));
  CHECK(!r.seen(nullptr, 3000));
  char longId[64];
  memset(longId, 'x', sizeof(longId) - 1);
  longId[63] = 0;
  CHECK(!r.seen(longId, 3000));
  CHECK(!r.seen(longId, 3000));            // too long: not recorded
  // Capacity: the oldest entry is replaced.
  r.clear();
  char id[8];
  for (int i = 0; i < 20; ++i) {
    snprintf(id, sizeof(id), "id%d", i);
    CHECK(!r.seen(id, 5000));
  }
  CHECK(!r.seen("id0", 5001));             // pushed out
  CHECK(r.seen("id19", 5001));
  // millis() wrap-around.
  r.clear();
  CHECK(!r.seen("w", 0xFFFFFF00u));
  CHECK(r.seen("w", 0x00000100u));
}

static void testStateRevision() {
  StateRevision a;
  a.begin(5);
  const uint64_t r0 = a.value();
  CHECK(!a.bump());
  CHECK(a.value() > r0);
  // A later boot is always newer than anything of an earlier boot.
  StateRevision b;
  b.begin(6);
  for (int i = 0; i < 1000; ++i) a.bump();
  CHECK(b.value() > a.value());
  // Sequence exhaustion advances the boot counter.
  StateRevision c;
  c.begin(7);
  uint64_t last = c.value();
  bool advanced = false;
  for (uint32_t i = 0; i <= StateRevision::kSeqMax; ++i) {
    advanced |= c.bump();
    CHECK(c.value() > last);
    last = c.value();
  }
  CHECK(advanced);
  CHECK(c.boot() == 8);
}

static void testCloudSync() {
  CHECK(cloudSyncOf(false, false, 5, 0) == CloudSync::Off);
  CHECK(cloudSyncOf(true, true, 5, 5) == CloudSync::Synced);
  CHECK(cloudSyncOf(true, true, 6, 5) == CloudSync::Pending);
  CHECK(cloudSyncOf(true, false, 6, 5) == CloudSync::Pending);
  CHECK(cloudSyncOf(true, false, 5, 5) == CloudSync::Disconnected);
  CHECK(strcmp(toString(CloudSync::Pending), "pending") == 0);
  CHECK(strcmp(toString(CloudSync::Synced), "synced") == 0);
}

static void testChannels() {
  auto json = [](uint8_t number, const ChannelState& st) {
    JsonDocument doc;
    channelToJson(number, st, doc.to<JsonObject>());
    std::string text;
    serializeJson(doc, text);
    return text;
  };
  ChannelState st{};
  st.capability = Capability::Cover;
  st.name = "Salon";
  st.lastSource = CommandSource::App;
  st.position = 39.6f;
  st.positionEstimated = st.positionKnown = true;
  st.motion = ChannelMotion::Opening;
  st.hasTarget = true;
  st.target = 60;
  st.stateName = "opening";
  CHECK(json(3, st) == R"({"ch":3,"name":"Salon","cap":"cover","state":"opening","position":40,"estimated":true,)"
                       R"("positionKnown":true,"motion":"opening","target":60,"source":"app"})");
  st = ChannelState{};
  st.capability = Capability::OnOff;
  st.name = "x";
  st.lastSource = CommandSource::Button;
  st.on = true;
  CHECK(json(1, st) == R"({"ch":1,"name":"x","cap":"onoff","on":true,"source":"button"})");
}

int main() {
  testBackoff();
  testRecentIds();
  testStateRevision();
  testCloudSync();
  testChannels();
  if (gFailures) {
    printf("%d check(s) failed\n", gFailures);
    return 1;
  }
  printf("all sync checks passed\n");
  return 0;
}
