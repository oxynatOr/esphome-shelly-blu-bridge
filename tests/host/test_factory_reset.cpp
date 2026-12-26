// Host test of FactoryResetTask: the remembered passkey may only go once the device acknowledged the reset, and a
// connection that ends before that is a failure, not "done".
//
// Build and run: tests/host/run_tests.sh

#include <cstdio>

#include "fakes.h"
#include "../../components/shelly_blu_bridge/shelly_blu_basic_tasks.h"

using namespace esphome::shelly_blu_bridge;
using namespace esphome::shelly_blu_bridge::host_test;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, ...)                               \
  do {                                                 \
    g_checks++;                                        \
    if (!(cond)) {                                     \
      g_failures++;                                    \
      std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      std::printf(__VA_ARGS__);                        \
      std::printf("\n");                               \
    }                                                  \
  } while (0)

class ResetHost : public FakeHost {
 public:
  using FakeHost::FakeHost;
  int resets{0}, done{0}, finished_ok{0}, failed{0};
  void task_device_reset() override { this->resets++; }
  void task_done(ShellyBluTask *, bool) override { this->done++; }
  void task_finish(ShellyBluTask *, const char *) override { this->finished_ok++; }
  void task_fail(ShellyBluTask *, const char *, const char *) override { this->failed++; }
};

struct ResetRig {
  FakeLink link;
  FakeTimers timers;
  FakeDevice device;
  ResetHost host{link, timers, device};
  FactoryResetTask task;
};

static void test_confirmed() {
  ResetRig r;
  r.task.on_start(r.host);
  r.task.on_connected(r.host);
  CHECK(r.host.resets == 0, "nothing forgotten before the device answered");
  r.link.finish_write(true);
  CHECK(r.host.resets == 1, "forgotten once the reset is confirmed");
  CHECK(r.task.on_status_19(r.host), "status 19 is expected after the command");
  r.task.on_disconnected(r.host, true);
  CHECK(r.host.finished_ok == 1 && r.host.failed == 0, "done");
}

static void test_link_lost_before_the_write() {
  ResetRig r;
  r.task.on_start(r.host);
  r.task.on_connected(r.host);
  CHECK(!r.task.on_status_19(r.host), "status 19 before the command is not expected");
  r.task.on_disconnected(r.host, true);
  CHECK(r.host.resets == 0 && r.host.finished_ok == 0 && r.host.failed == 1, "failed, passkey kept");
}

static void test_write_refused() {
  ResetRig r;
  r.task.on_start(r.host);
  r.task.on_connected(r.host);
  r.link.finish_write(false);
  CHECK(r.host.resets == 0 && r.host.done == 1 && r.link.count("disconnect") == 1, "refused, passkey kept");
}

static void test_second_run_starts_clean() {
  ResetRig r;
  r.task.on_start(r.host);
  r.task.on_connected(r.host);
  r.link.finish_write(true);
  r.task.on_disconnected(r.host, true);
  r.task.on_start(r.host);
  r.task.on_disconnected(r.host, true);
  CHECK(r.host.failed == 1 && r.host.resets == 1, "the first run's confirmation does not count for the second");
}

int main() {
  test_confirmed();
  test_link_lost_before_the_write();
  test_write_refused();
  test_second_run_starts_clean();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
