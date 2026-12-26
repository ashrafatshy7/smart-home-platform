#pragma once
// Runs work from other tasks (the HTTP / WebSocket server) in the main loop, so
// application state is only ever touched from one task (the firmware's rule).
//
// call() waits for the main loop to run the job; the job owns its input and
// output, so a caller that gives up (timeout) never leaves a dangling reference.
// The main loop never waits for another task.

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <atomic>
#include <functional>
#include <memory>

namespace sc {

// Who gets a waiting job: the main loop that runs it, or the caller that gives up.
// Exactly one of them, so a job never runs after its caller reported a failure.
class JobGate {
 public:
  bool start() { return take(kRunning); }    // main loop: false = the caller gave up
  bool cancel() { return take(kCancelled); }  // caller: false = it is running or done

 private:
  enum : uint8_t { kWaiting, kRunning, kCancelled };
  bool take(uint8_t to) {
    uint8_t from = kWaiting;
    return state_.compare_exchange_strong(from, to);
  }
  std::atomic<uint8_t> state_{kWaiting};
};

struct BridgeJob {
  std::function<void(BridgeJob&)> fn;
  String in;        // request body / frame
  String out;       // response body / frame
  int status = 500;
  int fd = -1;
  SemaphoreHandle_t done = nullptr;
  JobGate gate;
  ~BridgeJob() {
    if (done) vSemaphoreDelete(done);
  }
};

class MainBridge {
 public:
  bool begin();
  // From another task. Returns the finished job, or nullptr on timeout / overload:
  // then the job did not run and never will.
  std::shared_ptr<BridgeJob> call(std::function<void(BridgeJob&)> fn, String in, int fd, uint32_t timeoutMs);
  // From another task, without waiting.
  bool post(std::function<void(BridgeJob&)> fn, int fd);
  // Main loop: runs every queued job.
  void poll();

 private:
  QueueHandle_t queue_ = nullptr;
};

}  // namespace sc
