// Host test of PairingCoordinator: the global pairing window, the race between devices that raise the pairing
// flag, the report of unknown devices, the started/finished reports and the model table.
//
// Build and run: tests/host/run_tests.sh

#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "../../components/shelly_blu_bridge/pairing_coordinator.h"

using namespace esphome;
using namespace esphome::shelly_blu_bridge;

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

class Device : public ShellyBluDevice {
 public:
  int provisioning_starts{0};
  void start_provisioning() override { this->provisioning_starts++; }
};

struct Rig {
  PairingCoordinator pc;
  text_sensor::TextSensor status;
  Device a, b;
  std::vector<std::string> events;
  Rig() {
    host_test_clock() = 1000;
    pc.set_status_sensor(&status);
    pc.add_on_started_callback([this]() { events.push_back("started"); });
    pc.add_on_finished_callback([this](bool ok) { events.push_back(ok ? "finished:ok" : "finished:failed"); });
    a.set_mac_address(0xAA, 0xBB, 0xCC, 0x00, 0x20, 0x01);
    b.set_mac_address(0xAA, 0xBB, 0xCC, 0x00, 0x20, 0x04);
  }
  int count(const std::string &e) const {
    int n = 0;
    for (const auto &x : events)
      n += x == e;
    return n;
  }
};

static void test_window_and_winner() {
  Rig r;
  r.pc.claim(&r.a, 0x0002);  // no window open: nobody is asking
  r.pc.run();
  CHECK(r.a.provisioning_starts == 0, "a device in pairing mode is left alone while no window is open");

  CHECK(r.pc.open_window(), "opens");
  CHECK(r.pc.window_open() && r.status.state == "Waiting for a device", "status: %s", r.status.state.c_str());
  CHECK(!r.pc.open_window(), "a second press while the window is open is refused");

  r.pc.claim(&r.a, 0x0002);
  r.pc.claim(&r.b, 0x0001);  // later in the same window: ignored
  r.pc.run();
  CHECK(r.a.provisioning_starts == 1 && r.b.provisioning_starts == 0, "the first device wins");
  CHECK(!r.pc.window_open(), "the window closes with the winner");
  CHECK(r.status.state == "SBDW-002C", "status names the model: %s", r.status.state.c_str());

  r.pc.run();
  CHECK(r.a.provisioning_starts == 1, "the winner is handed over once");
}

static void test_winner_of_unknown_model() {
  Rig r;
  r.pc.open_window();
  r.pc.claim(&r.a, 0x00FF);
  r.pc.run();
  CHECK(r.a.provisioning_starts == 1 && r.status.state == "Pairing", "a model we have no name for still pairs: %s",
        r.status.state.c_str());
}

static void test_window_expiry() {
  Rig r;
  r.pc.open_window();
  host_test_clock() += GLOBAL_PAIR_WINDOW_MS - 1;
  r.pc.run();
  CHECK(r.pc.window_open(), "still open one millisecond early");
  host_test_clock() += 1;
  r.pc.run();
  CHECK(!r.pc.window_open(), "closed at the end");
  CHECK(r.status.state == "Nothing entered pairing mode", "status: %s", r.status.state.c_str());
  CHECK(r.count("finished:failed") == 1, "reported as a failed run, as no device ever could");
  r.pc.run();
  CHECK(r.count("finished:failed") == 1, "and only once");
}

static void test_started_and_finished() {
  Rig r;
  r.pc.report_started();
  r.pc.report_started();
  CHECK(r.count("started") == 1, "start reports are ignored until the run is over (global window handing over)");
  r.pc.report_finished(true);
  CHECK(r.count("finished:ok") == 1, "finished fires");
  r.pc.report_started();
  CHECK(r.count("started") == 2, "a new run reports again");
}

static void test_unknown_devices() {
  Rig r;
  r.pc.open_window();
  const uint8_t addr[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x20, 0x99};
  r.pc.report_unknown_device(addr, 0x0011);
  r.pc.report_unknown_device(addr, 0x0011);
  r.pc.run();
  size_t sku = 0;
  for (const auto &h : r.status.history)
    sku += h == "SBHT-203C";
  CHECK(sku == 1, "named once per window, not once per advertisement (%u)", (unsigned) sku);
  CHECK(r.a.provisioning_starts == 0, "an unknown device is reported, never paired");

  const uint8_t other[6] = {1, 2, 3, 4, 5, 6};
  r.pc.report_unknown_device(other, 0x7777);
  r.pc.run();
  CHECK(r.status.state == "Unknown device", "unknown model id: %s", r.status.state.c_str());

  // A new window starts with a clean list.
  r.pc.claim(&r.a, 0x0002);
  r.pc.run();  // closes the window
  r.pc.open_window();
  r.pc.report_unknown_device(addr, 0x0011);
  r.pc.run();
  sku = 0;
  for (const auto &h : r.status.history)
    sku += h == "SBHT-203C";
  CHECK(sku == 2, "named again in the next window (%u)", (unsigned) sku);
}

static void test_model_table() {
  const ShellyModel *m = shelly_model_by_id(0x0002);
  CHECK(m != nullptr && std::string(m->sku) == "SBDW-002C", "Door/Window");
  m = shelly_model_by_id(0x0011);
  CHECK(m != nullptr && std::string(m->sku) == "SBHT-203C", "H&T ZB");
  m = shelly_model_by_id(0x0013);
  CHECK(m != nullptr && std::string(m->sku) == "SBMO-103Z", "Motion ZB");
  m = shelly_model_by_id(0x0021);
  CHECK(m != nullptr && std::string(m->sku) == "SBDW-302C", "Door/Window Outdoor ZB");
  m = shelly_model_by_id(0x0020);
  CHECK(m != nullptr && std::string(m->sku) == "SBDW-203C", "Door/Window Mini ZB");
  m = shelly_model_by_id(0x0006);
  CHECK(m != nullptr && std::string(m->sku) == "SBBT-004CEU", "0x0006 is the Wall Switch 4");
  m = shelly_model_by_id(0x0007);
  CHECK(m != nullptr && std::string(m->sku) == "SBBT-004CUS", "0x0007 is the RC Button 4, a different product");
  CHECK(shelly_model_by_id(0xBEEF) == nullptr, "an unknown id is not an error");

  std::set<uint16_t> ids;
  std::set<std::string> skus;
  for (const auto &model : SHELLY_MODELS) {
    CHECK(ids.insert(model.id).second, "duplicate model id 0x%04X", model.id);
    CHECK(skus.insert(model.sku).second, "duplicate sku %s", model.sku);
  }
}

int main() {
  test_window_and_winner();
  test_winner_of_unknown_model();
  test_window_expiry();
  test_started_and_finished();
  test_unknown_devices();
  test_model_table();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
