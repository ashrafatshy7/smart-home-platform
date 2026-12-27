// Host test: moving the firmware 2.x data (NvsMigration) with storage errors at every
// point, and the hand-over of jobs between tasks (JobGate).

#include <nvs.h>
#include <stdio.h>

#include "../src/core/Log.h"
#include "../src/core/MainBridge.h"
#include "../src/core/NvsMigration.h"

using namespace sc;

FakeNvs gNvs;
uint32_t gNowMs = 0;
int gPin[64];
bool gPinReady[64];

namespace sc {
void Log::write(LogLevel, const char*, const char*, ...) {}
}  // namespace sc

static int gFailures = 0;
#define CHECK(cond)                                            \
  do {                                                         \
    if (!(cond)) {                                             \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                             \
    }                                                          \
  } while (0)

static NvsValue text(const char* s) { return NvsValue{NVS_TYPE_STR, {s, s + strlen(s) + 1}}; }
static void old2x() {
  gNvs = FakeNvs{};
  gNvs.part[1]["sc_cfg"]["json"] = text("settings");
  gNvs.part[1]["sc_id"]["code"] = text("setup code");
  gNvs.part[1]["sc_pos"]["p0"] = NvsValue{NVS_TYPE_BLOB, {1, 2, 3, 4}};
  gNvs.part[1]["nvs.net80211"]["sta"] = text("driver");
}
static bool marked() { return gNvs.part[0]["sc_sys"].count("migrated") != 0; }
static bool allThere() {
  return gNvs.part[0]["sc_cfg"].count("json") && gNvs.part[0]["sc_id"].count("code") && gNvs.part[0]["sc_pos"].count("p0");
}

static void testMigration() {
  printf("Moving the 2.x data\n");
  old2x();
  NvsMigration::run();
  CHECK(marked() && allThere() && gNvs.erased && !gNvs.part[0].count("nvs.net80211"));

  printf("The old area cannot be read: tried again, nothing erased\n");
  old2x();
  gNvs.initError = ESP_ERR_NO_MEM;
  NvsMigration::run();
  CHECK(!marked() && !gNvs.erased);
  gNvs.initError = ESP_OK;
  NvsMigration::run();
  CHECK(marked() && allThere() && gNvs.erased);

  printf("No 2.x data there\n");
  old2x();
  gNvs.initError = ESP_ERR_NVS_NO_FREE_PAGES;
  NvsMigration::run();
  CHECK(marked() && !gNvs.erased);

  printf("The list of entries breaks off at each point\n");
  for (int at = 0; at < 4; ++at) {
    old2x();
    gNvs.scanFailsAt = at;
    NvsMigration::run();
    CHECK(!marked() && !gNvs.erased);
    gNvs.scanFailsAt = -1;
    NvsMigration::run();
    CHECK(marked() && allThere());
  }

  printf("One entry fails: once is repeated, always keeps the old area\n");
  old2x();
  gNvs.failKey = "code";
  gNvs.failCount = 1;
  NvsMigration::run();
  CHECK(marked() && allThere() && gNvs.erased);
  old2x();
  gNvs.failKey = "code";
  gNvs.failCount = 100;
  NvsMigration::run();
  CHECK(!marked() && !gNvs.erased);
  // Until the next start the user changed the settings: they stay, and the old copy too.
  gNvs.part[0]["sc_cfg"]["json"] = text("changed");
  gNvs.failCount = 0;
  NvsMigration::run();
  CHECK(marked() && allThere() && !gNvs.erased);
  CHECK(gNvs.part[0]["sc_cfg"]["json"].data == text("changed").data);
}

static void testJobGate() {
  printf("A job runs or is cancelled, never both\n");
  JobGate a;
  CHECK(a.start() && !a.cancel() && !a.start());
  JobGate b;
  CHECK(b.cancel() && !b.start() && !b.cancel());
}

int main() {
  testMigration();
  testJobGate();
  if (gFailures) {
    printf("%d check(s) failed\n", gFailures);
    return 1;
  }
  printf("All migration tests passed\n");
  return 0;
}
