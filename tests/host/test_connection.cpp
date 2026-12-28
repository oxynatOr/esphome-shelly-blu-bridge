// Host test of ConnectionManager: how the state gets out of a disconnect, also when the link goes down at an unlucky
// moment, when the request fails and when the event never comes. The test plays the NimBLE controller.
//
// Build and run: tests/host/run_tests.sh

#include <cstdio>
#include <functional>

#include "esphome/core/hal.h"
#include "host/ble_hs.h"
#include "../../components/shelly_blu_bridge/connection_manager.h"
#include "../../components/shelly_blu_bridge/const.h"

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

// ---- The controller ----

struct Ble {
  int scans{0}, connects{0}, connect_cancels{0}, terminates{0};
  int terminate_rc{0};
  int32_t connect_ms{0};  // how long the last attempt may take
  std::function<void()> on_terminate;  // what happens while the call runs
};
static Ble ble;

int ble_gap_disc(uint8_t, int32_t, const ble_gap_disc_params *, ble_gap_event_fn *, void *) {
  ble.scans++;
  return 0;
}
int ble_gap_disc_cancel() { return 0; }
int ble_gap_connect(uint8_t, const ble_addr_t *, int32_t duration_ms, const ble_gap_conn_params *, ble_gap_event_fn *, void *) {
  ble.connects++;
  ble.connect_ms = duration_ms;
  return 0;
}
int ble_gap_conn_cancel() {
  ble.connect_cancels++;
  return 0;
}
int ble_gap_terminate(uint16_t, uint8_t) {
  ble.terminates++;
  if (ble.on_terminate)
    ble.on_terminate();
  return ble.terminate_rc;
}
int ble_hs_id_gen_rnd(int, ble_addr_t *) { return 0; }
int ble_hs_id_set_rnd(const uint8_t *) { return 0; }
int ble_store_read(int, const ble_store_key *, ble_store_value *) { return 5; }
int ble_store_util_delete_peer(const ble_addr_t *) { return 0; }
int ble_store_util_bonded_peers(ble_addr_t *, int *num, int) {
  *num = 0;
  return 0;
}

// ---- The bridge ----

class Device : public ShellyBluDevice {
 public:
  bool needs_connection() const override { return this->needs; }
  bool connects_when_heard() const override { return this->when_heard; }
  uint32_t connect_retry_ms() const override { return this->retry_ms; }
  uint32_t retry_ms{0};
  bool needs{false};
  bool when_heard{false};
};

struct Rig : public ConnectionHost {
  ConnectionManager conn{*this, nullptr, nullptr};
  Device a, b;
  int link_gone_calls{0};

  Rig() {
    ble = Ble{};
    host_test_clock() = 1000;
  }
  void conn_load_handles(ShellyBluDevice *) override {}
  bool conn_has_pending_rpc() const override { return false; }
  void conn_link_gone() override {
    this->link_gone_calls++;
    this->disconnect_event();
  }

  // Connected to `a` and in use.
  void connect() {
    this->conn.request_connection(&this->a);
    this->conn.conn_handle = 1;
    this->conn.set_state(BridgeState::CONNECTED);
  }
  // What the bridge does on BLE_GAP_EVENT_DISCONNECT.
  void disconnect_event() {
    this->conn.on_link_down();
    this->conn.active_device = nullptr;
    if (this->conn.state != BridgeState::DISCONNECTING) {
      this->conn.set_state(BridgeState::ERROR);
      this->conn.start_scan();
    } else {
      this->conn.connect_next();
    }
  }
  void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 100) {
      host_test_clock() += 100;
      this->conn.check_health(millis());
    }
  }
  const char *state() const { return bridge_state_to_str(this->conn.state); }
};

static void test_plain_disconnect() {
  Rig r;
  r.connect();
  r.conn.disconnect();
  CHECK(r.conn.state == BridgeState::DISCONNECTING && ble.terminates == 1, "state: %s", r.state());
  r.disconnect_event();
  CHECK(r.conn.state == BridgeState::IDLE, "state: %s", r.state());
}

static void test_device_was_faster() {
  Rig r;
  r.connect();
  r.disconnect_event();
  const BridgeState before = r.conn.state;
  r.conn.disconnect();
  CHECK(r.conn.state == before && ble.terminates == 0, "disconnect() without a link changes nothing: %s", r.state());
  r.run(6000);
  CHECK(r.conn.state == BridgeState::IDLE, "recovers: %s", r.state());
}

// The event arrives while disconnect() is still in ble_gap_terminate(): the next device must get its turn, and the
// lock must not be held during the call.
static void test_event_during_the_request() {
  Rig r;
  r.connect();
  r.conn.request_connection(&r.b);
  ble.terminate_rc = BLE_HS_ENOTCONN;
  ble.on_terminate = [&r]() { r.disconnect_event(); };
  r.conn.disconnect();
  CHECK(r.conn.state == BridgeState::CONNECTING && r.conn.active_device == &r.b, "state: %s", r.state());
}

// The reported hang: DISCONNECTING with no link behind it.
static void test_state_without_a_link() {
  for (BridgeState s : {BridgeState::ENCRYPTING, BridgeState::DISCOVERING, BridgeState::SUBSCRIBING,
                        BridgeState::CONNECTED, BridgeState::DISCONNECTING}) {
    Rig r;
    r.conn.set_state(s);
    r.run(LINK_MISSING_GRACE_MS - 100);
    CHECK(r.conn.state == s, "left alone at first, the disconnect handler may still run: %s", r.state());
    r.run(300);
    CHECK(r.conn.state == BridgeState::IDLE && r.conn.scan_active, "%s ends in idle and scanning: %s",
          bridge_state_to_str(s), r.state());
  }

  Rig r;
  r.conn.set_state(BridgeState::DISCONNECTING);
  r.conn.request_connection(&r.a);  // waits for the bridge
  CHECK(ble.connects == 0, "queued");
  r.run(LINK_MISSING_GRACE_MS + 300);
  CHECK(r.conn.state == BridgeState::CONNECTING && ble.connects == 1, "the waiting device connects: %s", r.state());
}

static void test_request_failed() {
  Rig r;
  r.connect();
  ble.terminate_rc = BLE_HS_ECONTROLLER;
  r.conn.disconnect();
  r.run(DISCONNECT_TIMEOUT_MS - 100);
  CHECK(ble.terminates == 1, "gives the disconnect its time");
  ble.terminate_rc = 0;
  r.run(300);
  CHECK(ble.terminates == 2 && r.link_gone_calls == 0, "then asks again (%d)", ble.terminates);
  r.run(5000);
  CHECK(ble.terminates == 2, "and waits again, not once per loop (%d)", ble.terminates);
  r.disconnect_event();
  CHECK(r.conn.state == BridgeState::IDLE, "state: %s", r.state());
}

static void test_event_never_came() {
  Rig r;
  r.connect();
  r.conn.disconnect();
  ble.terminate_rc = BLE_HS_ENOTCONN;
  r.run(DISCONNECT_TIMEOUT_MS + 300);
  CHECK(r.link_gone_calls == 1, "the bridge winds the connection up itself (%d)", r.link_gone_calls);
  CHECK(r.conn.state == BridgeState::IDLE, "state: %s", r.state());
}

static void test_connect_attempt_hangs() {
  Rig r;
  r.conn.request_connection(&r.a);
  CHECK(r.conn.state == BridgeState::CONNECTING, "state: %s", r.state());
  r.run(CONNECT_TIMEOUT_MS + 300);
  CHECK(ble.connect_cancels == 1 && r.conn.state == BridgeState::ERROR, "attempt ended: %s", r.state());
  r.run(6000);
  CHECK(r.conn.state == BridgeState::IDLE, "state: %s", r.state());
}

// The NimBLE task can enter a state after loop() took its time stamp: that is no timeout.
static void test_state_newer_than_now() {
  Rig r;
  r.connect();
  const uint32_t now = millis();
  host_test_clock() += 5;
  r.conn.disconnect();
  r.conn.check_health(now);
  CHECK(ble.terminates == 1, "no instant timeout (%d)", ble.terminates);
}

static void test_scan_while_connected() {
  Rig r;
  r.connect();
  r.conn.scan_active = false;  // as connect_() leaves it
  r.run(SCAN_RESUME_DELAY_MS);
  CHECK(ble.scans == 0, "not right after the connect (%d)", ble.scans);
  r.run(300);
  CHECK(ble.scans == 1 && r.conn.scan_active, "then the scan is back (%d)", ble.scans);
  r.run(3000);
  CHECK(ble.scans == 1 && r.conn.state == BridgeState::CONNECTED, "started once: %d %s", ble.scans, r.state());
  r.conn.request_connection(&r.b);
  r.conn.disconnect();
  r.disconnect_event();
  CHECK(r.conn.state == BridgeState::CONNECTING && !r.conn.scan_active, "the next connect stops it: %s", r.state());
}

static void test_no_scan_before_connected() {
  for (BridgeState s : {BridgeState::ENCRYPTING, BridgeState::DISCOVERING, BridgeState::SUBSCRIBING,
                        BridgeState::DISCONNECTING}) {
    Rig r;
    r.conn.conn_handle = 1;
    r.conn.set_state(s);
    r.run(3000);
    CHECK(ble.scans == 0, "no scan in %s (%d)", bridge_state_to_str(s), ble.scans);
  }
}

// A TRV with a command: the bridge keeps listening to the others until the TRV sends.
static void test_connects_when_heard() {
  Rig r;
  r.a.when_heard = true;
  r.a.retry_ms = 8000;
  r.conn.start_scan();
  r.conn.on_device_heard(&r.a);
  CHECK(ble.connects == 0, "nothing to do, no connection");
  r.a.needs = true;
  r.conn.request_connection(&r.a);
  r.run(5000);
  CHECK(ble.connects == 0 && r.conn.scan_active && r.conn.queue_empty(), "waits and scans: %s", r.state());
  r.conn.on_device_heard(&r.a);
  CHECK(ble.connects == 1 && r.conn.state == BridgeState::CONNECTING && r.conn.active_device == &r.a,
        "connects when heard: %s", r.state());
  CHECK(ble.connect_ms == CONNECT_ATTEMPT_HEARD_MS, "with a short attempt (%d)", (int) ble.connect_ms);

  // The rest of the burst was missed: a second attempt follows directly and has its full time.
  r.run(CONNECT_ATTEMPT_HEARD_MS);
  CHECK(r.conn.on_connect_timeout(), "no error for this device");
  CHECK(ble.connects == 2 && ble.connect_ms == 8000 && r.conn.active_device == &r.a &&
            r.conn.state == BridgeState::CONNECTING, "tries on (%d ms): %s", (int) ble.connect_ms, r.state());
  r.run(8000);
  CHECK(ble.connect_cancels == 0 && r.conn.state == BridgeState::CONNECTING, "not cut short: %s", r.state());

  // Missed again: back to scanning, then the next advertisement, with a short attempt first.
  CHECK(r.conn.on_connect_timeout(), "still no error");
  CHECK(r.conn.state == BridgeState::IDLE && r.conn.scan_active && r.conn.active_device == nullptr, "scans: %s",
        r.state());
  r.conn.on_device_heard(&r.a);
  CHECK(ble.connects == 3 && ble.connect_ms == CONNECT_ATTEMPT_HEARD_MS && r.conn.state == BridgeState::CONNECTING,
        "tries again: %s", r.state());
}

static void test_retry_time() {
  Rig r;
  r.a.when_heard = r.a.needs = true;
  r.conn.on_device_heard(&r.a);
  r.conn.on_connect_timeout();
  CHECK(ble.connects == 1 && r.conn.state == BridgeState::IDLE && r.conn.scan_active, "0: no second attempt: %s",
        r.state());
  // As long as the first attempt: still only one of them.
  r.a.retry_ms = CONNECT_ATTEMPT_HEARD_MS;
  r.conn.on_device_heard(&r.a);
  r.conn.on_connect_timeout();
  r.conn.on_connect_timeout();
  CHECK(ble.connects == 3 && r.conn.state == BridgeState::IDLE, "one second attempt (%d): %s", ble.connects, r.state());
}

static void test_heard_while_busy() {
  Rig r;
  r.b.when_heard = r.b.needs = true;
  r.b.retry_ms = 8000;
  r.connect();
  r.conn.request_connection(&r.b);
  r.conn.on_device_heard(&r.b);
  CHECK(ble.connects == 1 && r.conn.active_device == &r.a, "does not disturb the open connection");
  r.conn.disconnect();
  r.disconnect_event();
  CHECK(ble.connects == 1 && r.conn.state == BridgeState::IDLE, "nor connects blindly after it: %s", r.state());
  r.conn.on_device_heard(&r.b);
  CHECK(ble.connects == 2 && r.conn.active_device == &r.b, "connects when heard: %s", r.state());
  // Someone else asked in the meantime and gets its turn after the missed attempt.
  r.conn.request_connection(&r.a);
  r.conn.on_connect_timeout();
  CHECK(ble.connects == 3 && r.conn.active_device == &r.a, "the queue goes on: %s", r.state());
}

// All other devices are awake only for a moment: connect at once, and a timeout is an error as before.
static void test_other_devices_connect_at_once() {
  Rig r;
  r.conn.request_connection(&r.a);
  CHECK(ble.connects == 1 && ble.connect_ms == CONNECT_ATTEMPT_MS, "at once, long attempt (%d)", (int) ble.connect_ms);
  CHECK(!r.conn.on_connect_timeout() && r.conn.state == BridgeState::CONNECTING, "left to the error path: %s",
        r.state());
}

int main() {
  test_connects_when_heard();
  test_retry_time();
  test_heard_while_busy();
  test_other_devices_connect_at_once();
  test_scan_while_connected();
  test_no_scan_before_connected();
  test_plain_disconnect();
  test_device_was_faster();
  test_event_during_the_request();
  test_state_without_a_link();
  test_request_failed();
  test_event_never_came();
  test_connect_attempt_hangs();
  test_state_newer_than_now();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
