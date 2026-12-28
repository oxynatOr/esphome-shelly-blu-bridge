// Host test of the small tasks: their callbacks run in the NimBLE task, so an entity must not be published there but
// only in the next loop() (FakeHost::run_deferred).
//
// Build and run: tests/host/run_tests.sh

#include <cstdio>

#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "fakes.h"
#include "../../components/shelly_blu_bridge/shelly_blu_basic_tasks.h"
#include "../../components/shelly_blu_bridge/shelly_blu_switch_tasks.h"

using namespace esphome;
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

using States = std::vector<bool>;

static void test_switch_write_ok() {
  Rig r;
  switch_::Switch entity;
  SwitchSettingTask task("beacon", UUID_PASSKEY_LE, false);
  task.set_entity(&entity);
  task.request(true);
  task.on_connected(r.host);
  r.link.finish_write(true);
  CHECK(entity.history.empty(), "not published from the write callback");
  CHECK(task.enabled() && r.host.settings_changed == 1, "taken over and saved");
  r.host.run_deferred();
  CHECK(entity.history == States{true}, "published in loop()");
  task.on_disconnected(r.host, true);
  r.host.run_deferred();
  CHECK(entity.history.size() == 1, "once");
  CHECK(r.host.finished.size() == 1, "the task ends with the disconnect");
}

static void test_switch_write_failed() {
  Rig r;
  switch_::Switch entity;
  SwitchSettingTask task("beacon", UUID_PASSKEY_LE, false);
  task.set_entity(&entity);
  task.request(true);
  task.on_connected(r.host);
  r.link.finish_write(false);
  CHECK(entity.history.empty(), "not published from the write callback");
  r.host.run_deferred();
  CHECK(entity.history == States{false}, "the switch goes back to the old state");
  CHECK(r.host.settings_changed == 0, "nothing to save");
}

static void test_switch_link_lost() {
  Rig r;
  switch_::Switch entity;
  SwitchSettingTask task("beacon", UUID_PASSKEY_LE, false);
  task.set_entity(&entity);
  task.request(true);
  task.on_connected(r.host);
  task.on_disconnected(r.host, false);  // before the answer
  CHECK(entity.history.empty(), "not published from the disconnect");
  r.host.run_deferred();
  CHECK(entity.history == States{false}, "the switch goes back to the old state");
}

static void test_sample_read() {
  Rig r;
  text_sensor::TextSensor sensor;
  SampleReadTask task;
  task.set_sensor(&sensor);
  task.on_connected(r.host);
  r.link.finish_read(true, {0x44, 0x00, 0x07});
  CHECK(sensor.history.empty(), "not published from the read callback");
  r.host.run_deferred();
  CHECK(sensor.history.size() == 1 && !sensor.state.empty(), "published in loop(): %s", sensor.state.c_str());
}

int main() {
  test_switch_write_ok();
  test_switch_write_failed();
  test_switch_link_lost();
  test_sample_read();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
