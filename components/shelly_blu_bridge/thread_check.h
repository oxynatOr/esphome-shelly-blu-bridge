#pragma once

#include <cstdint>

// Thread checks (step S0 of the thread-safety plan). Off by default: the bridge option
// `thread_checks: true` defines SHELLY_BLU_THREAD_CHECKS and builds the code below. Without it the
// macro expands to nothing and the build is identical to one without this file.
//
// What it does:
//  * SHELLY_BLU_THREAD_CHECK("where") sits in code that is meant to run in the ESPHome main task. If it
//    runs in another task (in practice the NimBLE host task) the call is counted by name.
//  * The wait of every BTHome advertisement between the NimBLE task (enqueue) and loop() (dequeue)
//    is measured. With the define the enqueue also wakes the loop, which is what the planned design
//    would do, so the numbers show what marshalling would cost.
//  * Every 60 s loop() logs a summary at INFO level (tag "shelly_blu_thr") and starts over.

namespace esphome {
namespace shelly_blu_bridge {

#ifdef SHELLY_BLU_THREAD_CHECKS
void thread_check_init();                     // from setup(): remembers the main task
void thread_check_hit(const char *where);     // counts a call that runs outside the main task
void thread_check_latency(uint32_t wait_us);  // wait of one queue entry
void thread_check_tick();                     // from loop(): prints the summary every 60 s

// Placed at the top of loop(): measures how long the bridge's own loop() runs and how long the gap
// between two of its calls is. A long gap means something else held the main loop; a long run is us.
class ThreadCheckLoopScope {
 public:
  ThreadCheckLoopScope();
  ~ThreadCheckLoopScope();

 protected:
  uint32_t start_us_;
};
void thread_check_mark(uint8_t section);      // marks the end of a section of loop(), for slow-run reports
#define SHELLY_BLU_THREAD_CHECK(where) ::esphome::shelly_blu_bridge::thread_check_hit(where)
#define SHELLY_BLU_LOOP_MARK(section) ::esphome::shelly_blu_bridge::thread_check_mark(section)
#else
#define SHELLY_BLU_LOOP_MARK(section) \
  do {                                \
  } while (0)
#define SHELLY_BLU_THREAD_CHECK(where) \
  do {                                 \
  } while (0)
#endif

}  // namespace shelly_blu_bridge
}  // namespace esphome
