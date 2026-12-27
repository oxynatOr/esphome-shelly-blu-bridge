// Host test of ProvisioningTask: the whole run (bond, passkey, key read) against a fake link and fake timers,
// for the default model, the Door/Window style (pairing mode + press), and the gated style (RC4, RC ZB).
//
// Build and run: tests/host/run_tests.sh

#include <cstdio>
#include <string>
#include <vector>

#include "fakes.h"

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

static const std::vector<uint8_t> ZERO_KEY(16, 0x00);
static std::vector<uint8_t> real_key() {
  std::vector<uint8_t> k;
  for (uint8_t i = 0; i < 16; i++)
    k.push_back((uint8_t) (0xA0 + i));
  return k;
}

static BtHomeData press_frame() {
  BtHomeData d;
  d.has_button_event = true;
  d.button_event = 0x01;
  d.button_event_count = 1;
  d.button_events[0] = 0x01;
  return d;
}

// Drives a run up to the point where the key is read, on a model that needs neither pairing mode nor press.
static void bond_and_write(Rig &r) {
  r.task.start();
  r.task.on_connected(r.host);       // BOND done
  r.task.on_disconnected(r.host, true);  // the link we dropped ourselves
}

// ---------------------------------------------------------------------------------------------------------

static void test_default_run() {
  Rig r;
  r.task.start();
  CHECK(r.task.phase() == ProvPhase::BOND, "starts in BOND");
  CHECK(r.link.count("pairing_started") == 1 && r.link.count("delete_bond") == 1, "starts clean");
  CHECK(r.link.count("request_connection") == 1, "asks for the connection right away");
  CHECK(r.host.said_has("step:1:device AA:BB:CC:00:20:01"), "step 1 names the device");
  CHECK(r.host.said_has("instructions"), "the model's instructions are shown");
  CHECK(r.host.last_status() == "Waiting for button", "status: %s", r.host.last_status().c_str());
  CHECK(r.timers.has("prov_watchdog"), "watchdog armed");

  r.task.on_connected(r.host);  // bond succeeded
  CHECK(r.task.phase() == ProvPhase::WRITE_PASSKEY, "bond -> write passkey");
  CHECK(r.link.count("disconnect") == 1, "drops the link to reconnect encrypted");

  r.task.on_disconnected(r.host, true);
  CHECK(r.host.said_has("action:PRESS THE BUTTON ONCE:2"), "asks for a press that wakes the device");

  r.task.on_connected(r.host);  // reconnected: write the passkey
  const uint8_t want[4] = {0x40, 0xE2, 0x01, 0x00};  // 123456 little-endian
  CHECK(r.link.write_uuid.size() == 16 && std::memcmp(r.link.write_uuid.data(), UUID_PASSKEY_LE, 16) == 0,
        "writes the passkey characteristic");
  CHECK(r.link.write_data.size() == 4 && std::memcmp(r.link.write_data.data(), want, 4) == 0, "passkey bytes");
  CHECK(!r.link.write_no_rsp, "a write with response by default");

  r.link.finish_write(true);
  CHECK(r.task.phase() == ProvPhase::READ_KEY, "passkey written -> read key");
  CHECK(r.task.key_read_held_back(), "the key read waits for the device to reboot");
  r.timers.advance(500);
  CHECK(r.link.count("disconnect") == 2, "drops the link after the settle time");
  r.task.on_disconnected(r.host, true);
  CHECK(r.host.last_status() == "Waiting for reboot", "status after the passkey write");

  r.timers.advance(PROV_KEY_SETTLE_MS - 500);
  CHECK(!r.task.key_read_held_back(), "hold-back is over");
  CHECK(r.host.said_has("action:PRESS THE BUTTON ONCE:3"), "asks for the press that makes it advertise");
  CHECK(r.link.count("request_connection") == 1, "no blind connect for a model that is not kicked");

  r.task.on_connected(r.host);
  CHECK(r.link.read_uuid.size() == 16 && std::memcmp(r.link.read_uuid.data(), UUID_ENC_KEY_LE, 16) == 0,
        "reads the key characteristic");
  r.link.finish_read(true, ZERO_KEY);
  CHECK(r.task.phase() == ProvPhase::READ_KEY, "a zero key is not the end");
  CHECK(r.timers.has("prov_read_key_retry"), "retry scheduled");
  CHECK(r.host.pairing_finished_calls == 0, "not finished yet");

  r.timers.advance(PROV_KEY_RETRY_MS);
  r.task.on_connected(r.host);
  CHECK(r.task.read_key_attempts() == 2, "second attempt");
  r.link.finish_read(true, real_key());
  CHECK(r.task.phase() == ProvPhase::NONE, "done");
  CHECK(r.host.stored_key == real_key(), "the key was stored");
  CHECK(r.host.remembered == 123456, "the passkey is remembered for the next bond");
  CHECK(r.host.said_has("done") && r.host.last_status() == "Done", "announced done");
  CHECK(r.host.pairing_finished_calls == 1 && r.host.last_success, "reported success once");
  CHECK(r.timers.size() == 0, "no timer outlives the run (%u left)", (unsigned) r.timers.size());
}

// Button Tough 1 with key rotation: the run stops being the task's after the first real key, and ends with the passkey
// the model wrote last, not with the configured one.
static void test_model_takes_over_after_key() {
  Rig r;
  r.host.takes_over_after_key = true;
  bond_and_write(r);
  r.task.on_connected(r.host);
  r.link.finish_write(true);
  r.timers.advance(PROV_KEY_SETTLE_MS);
  r.task.on_connected(r.host);
  const int disconnects = r.link.count("disconnect");
  r.link.finish_read(true, ZERO_KEY);
  CHECK(r.host.handed_over_key.empty() && r.host.stored_key.empty(), "a zero key is neither handed over nor stored");
  CHECK(r.timers.has("prov_read_key_retry"), "it is read again instead");
  CHECK(r.link.count("disconnect") == disconnects + 1, "the retry needs a fresh connection");

  r.timers.advance(PROV_KEY_RETRY_MS);
  r.task.on_connected(r.host);
  r.link.finish_read(true, real_key());
  CHECK(r.host.handed_over_key == real_key(), "the real key goes to the model");
  CHECK(r.host.pairing_finished_calls == 0 && r.host.remembered == 0, "the run is not over");
  CHECK(r.link.count("disconnect") == disconnects + 1, "the model keeps the link for its next step");

  r.task.set_phase(ProvPhase::READ_KEY_FINAL);
  r.task.finish(654321);
  CHECK(r.host.remembered == 654321, "remembers the passkey the device has now: %u", (unsigned) r.host.remembered);
  CHECK(r.task.phase() == ProvPhase::NONE && r.host.pairing_finished_calls == 1 && r.host.last_success, "done");
}

static void test_is_zero_key() {
  std::vector<uint8_t> k(16, 0);
  CHECK(is_zero_key(k.data()), "all zero");
  k[15] = 1;
  CHECK(!is_zero_key(k.data()), "the last byte counts");
  k[15] = 0;
  k[0] = 1;
  CHECK(!is_zero_key(k.data()), "the first byte counts");
}

static void test_start_twice() {
  Rig r;
  r.task.start();
  r.task.start();
  CHECK(r.link.count("pairing_started") == 1, "a second start is ignored");
}

static void test_key_stays_zero() {
  Rig r;
  bond_and_write(r);
  r.task.on_connected(r.host);
  r.link.finish_write(true);
  for (int i = 1; i <= PROV_KEY_MAX_ATTEMPTS; i++) {
    r.timers.advance(PROV_KEY_SETTLE_MS);
    r.task.on_connected(r.host);
    r.link.finish_read(true, ZERO_KEY);
  }
  CHECK(r.task.phase() == ProvPhase::NONE, "gives up after %d attempts", PROV_KEY_MAX_ATTEMPTS);
  CHECK(r.host.abort_reason.find("still unencrypted") != std::string::npos, "reason: %s", r.host.abort_reason.c_str());
  CHECK(r.host.abort_hint.find("passkey must differ") != std::string::npos, "hint: %s", r.host.abort_hint.c_str());
  CHECK(r.host.pairing_finished_calls == 1 && !r.host.last_success, "reported failure once");
  CHECK(r.timers.size() == 0, "no timer left after the abort");
}

static void test_zero_key_on_model_without_encryption() {
  // A model that never encrypts (SBRC-005B): the first zero read is the outcome, not a reason to retry five times.
  Rig r;
  r.host.profile_data.supports_encrypted_bthome = false;
  bond_and_write(r);
  r.task.on_connected(r.host);
  r.link.finish_write(true);
  r.timers.advance(PROV_KEY_SETTLE_MS);
  r.task.on_connected(r.host);
  r.link.finish_read(true, ZERO_KEY);
  CHECK(r.task.phase() == ProvPhase::NONE, "ends after the first zero key");
  CHECK(r.host.abort_reason.empty() && r.host.last_success && r.host.pairing_finished_calls == 1, "as a success");
  CHECK(r.host.said_has("done_without_key") && !r.host.said_has("done"), "announced without a key");
  CHECK(r.host.stored_key.empty(), "no key stored");
  CHECK(r.host.remembered == 123456, "the passkey is remembered");
  CHECK(r.timers.size() == 0, "no timer left");
}

static void test_key_read_failures() {
  {
    Rig r;
    bond_and_write(r);
    r.task.on_connected(r.host);
    r.link.finish_write(true);
    r.timers.advance(PROV_KEY_SETTLE_MS);
    r.task.on_connected(r.host);
    r.link.finish_read(false, {});
    CHECK(r.host.abort_reason.find("could not be read") != std::string::npos, "read failed: %s",
          r.host.abort_reason.c_str());
  }
  {
    Rig r;
    bond_and_write(r);
    r.task.on_connected(r.host);
    r.link.finish_write(true);
    r.timers.advance(PROV_KEY_SETTLE_MS);
    r.task.on_connected(r.host);
    r.link.finish_read(true, std::vector<uint8_t>(8, 0x11));
    CHECK(r.host.abort_reason.find("wrong size") != std::string::npos, "wrong length: %s",
          r.host.abort_reason.c_str());
  }
}

static void test_passkey_without_response() {
  Rig r;
  r.host.profile_data.passkey_write_without_response = true;
  bond_and_write(r);
  r.task.on_connected(r.host);
  CHECK(r.link.write_no_rsp, "the RC ZB passkey goes out as Write Without Response");
  // The write ACK is not trusted: even a failed enqueue goes on to read the key back.
  r.link.finish_write(false);
  CHECK(r.task.phase() == ProvPhase::READ_KEY, "continues to the read even when the write reports failure");
}

static void test_watchdog() {
  {
    Rig r;
    r.task.start();
    r.timers.advance(PROV_WATCHDOG_MS);
    CHECK(r.task.phase() == ProvPhase::NONE, "the watchdog ends a stuck run");
    CHECK(r.host.abort_reason.find("stopped responding") != std::string::npos, "reason: %s",
          r.host.abort_reason.c_str());
  }
  {
    Rig r;
    bond_and_write(r);
    r.task.on_connected(r.host);
    r.link.finish_write(true);
    r.timers.advance(PROV_WATCHDOG_MS);
    CHECK(r.host.abort_reason.find("no button press arrived") != std::string::npos,
          "after the passkey write silence means nobody pressed: %s", r.host.abort_reason.c_str());
  }
}

static void test_status_19() {
  Rig r;
  bond_and_write(r);
  r.task.on_connected(r.host);
  r.link.finish_write(true);
  CHECK(r.task.on_status_19(r.host), "the reboot after the passkey write drops the link: expected");
  r.timers.advance(PROV_KEY_SETTLE_MS);
  r.task.on_connected(r.host);
  CHECK(!r.task.on_status_19(r.host), "once a read has started a status 19 is not expected");
}

// --- Door/Window: pairing mode, then a press for the passkey --------------------------------------------

static ProvisioningProfile sbdw_profile() {
  ProvisioningProfile p;
  p.requires_button_press = true;
  p.kick_read_key_connect = true;
  p.requires_pairing_mode = true;
  return p;
}

static void test_pairing_mode_wait() {
  Rig r;
  r.host.profile_data = sbdw_profile();
  r.task.start();
  CHECK(r.task.waiting_for_pairing_mode(), "waits for the pairing-mode flag");
  CHECK(r.link.count("request_connection") == 0, "does not connect outside pairing mode");
  CHECK(r.host.said_has("instructions") && r.host.last_status() == "Put the device into pairing mode",
        "tells the user how: %s", r.host.last_status().c_str());

  r.task.on_shelly_adv_flags(0x0000);
  CHECK(r.task.waiting_for_pairing_mode(), "a frame without the flag changes nothing");
  r.task.on_shelly_adv_flags(0x0010);
  CHECK(!r.task.waiting_for_pairing_mode() && r.link.count("request_connection") == 1,
        "the flag releases the connection");
  CHECK(r.host.said_has("step:2:pairing mode detected, bonding"), "step 2 narrated");
  CHECK(r.host.last_status() == "Bonding", "status");
}

static void test_pairing_mode_already_active() {
  Rig r;
  r.host.profile_data = sbdw_profile();
  r.task.on_shelly_adv_flags(0x0010);  // the device was put into pairing mode before the pair button
  set_clock(2000);
  r.task.start();
  CHECK(r.link.count("request_connection") == 1, "connects at once");
  CHECK(!r.host.said_has("instructions"), "does not tell the user to hold the button again");
  CHECK(r.host.said_has("step:2:pairing mode already active, bonding"), "narrates it");

  Rig stale;
  stale.host.profile_data = sbdw_profile();
  stale.task.on_shelly_adv_flags(0x0010);
  set_clock(1000 + PAIRING_MODE_FRESH_MS + 1);
  stale.task.start();
  CHECK(stale.link.count("request_connection") == 0 && stale.task.waiting_for_pairing_mode(),
        "an old flag does not count");
}

static void test_pairing_mode_timeouts() {
  {
    Rig r;
    r.host.profile_data = sbdw_profile();
    r.task.start();
    r.task.on_shelly_adv_flags(0x0000);  // heard, but never in pairing mode
    r.timers.advance(PROV_PAIRING_MODE_TIMEOUT_MS);
    CHECK(r.host.abort_reason == "the device never entered pairing mode", "reason: %s", r.host.abort_reason.c_str());
    CHECK(r.host.abort_hint == r.host.hint, "the hint is the model's own: %s", r.host.abort_hint.c_str());
  }
  {
    Rig r;
    r.host.profile_data = sbdw_profile();
    r.task.start();
    r.timers.advance(PROV_PAIRING_MODE_TIMEOUT_MS);
    CHECK(r.host.abort_reason.find("no advertisement from this device") != std::string::npos,
          "never heard: %s", r.host.abort_reason.c_str());
    CHECK(r.host.abort_hint.find("MAC") != std::string::npos, "hint points at the MAC: %s",
          r.host.abort_hint.c_str());
  }
}

static void test_press_gate_of_the_passkey() {
  Rig r;
  r.host.profile_data = sbdw_profile();
  r.task.start();
  r.task.on_shelly_adv_flags(0x0010);
  r.task.on_connected(r.host);  // bonded
  CHECK(r.task.phase() == ProvPhase::WRITE_PASSKEY, "bonded");
  r.task.on_disconnected(r.host, true);
  CHECK(r.task.waiting_for_press(), "stops and waits for the physical press");
  CHECK(r.host.said_has("action:PRESS THE BUTTON ONCE:3"), "banner with the right step (3 of 4)");
  CHECK(r.host.last_status() == "Press the button", "status");
  const int connects = r.link.count("request_connection");

  BtHomeData idle;
  CHECK(!r.task.on_bthome_data(idle), "a frame without a button event is not the press");
  CHECK(r.task.waiting_for_press(), "still waiting");
  CHECK(r.task.on_bthome_data(press_frame()), "the press is used up");
  CHECK(!r.task.waiting_for_press() && r.link.count("request_connection") == connects + 1, "connects for the write");
  CHECK(r.host.said_has("step:4:press seen, writing the passkey"), "step 4 narrated");
}

static void test_press_gate_timeout() {
  Rig r;
  r.host.profile_data = sbdw_profile();
  r.task.start();
  r.task.on_shelly_adv_flags(0x0010);
  r.task.on_connected(r.host);
  r.task.on_disconnected(r.host, true);
  r.timers.advance(PROV_PRESS_TIMEOUT_MS);
  CHECK(r.host.abort_reason.find("no button press arrived within 30s") != std::string::npos, "reason: %s",
        r.host.abort_reason.c_str());
  CHECK(r.task.phase() == ProvPhase::NONE && !r.task.waiting_for_press(), "run is over");
}

static void test_kicked_key_read() {
  Rig r;
  r.host.profile_data = sbdw_profile();
  r.task.start();
  r.task.on_shelly_adv_flags(0x0010);
  r.task.on_connected(r.host);
  r.task.on_disconnected(r.host, true);
  r.task.on_bthome_data(press_frame());
  r.task.on_connected(r.host);
  r.link.finish_write(true);
  const int connects = r.link.count("request_connection");
  r.timers.advance(PROV_KEY_SETTLE_MS);
  CHECK(r.link.count("request_connection") == connects + 1, "a model that sends nothing while idle is kicked");
  CHECK(r.host.said_has("action:PRESS THE BUTTON ONCE:4"), "banner step 4");
}

static void test_bond_failures() {
  {
    Rig r;
    r.task.start();
    r.task.on_disconnected(r.host, false);
    CHECK(r.host.abort_reason.find("never advertised") != std::string::npos, "silent device: %s",
          r.host.abort_reason.c_str());
  }
  {
    Rig r;
    r.task.start();
    r.task.on_shelly_adv_flags(0x0000);
    r.task.on_disconnected(r.host, false);
    CHECK(r.host.abort_reason.find("not in pairing mode") != std::string::npos, "no flag: %s",
          r.host.abort_reason.c_str());
    CHECK(r.host.abort_hint == r.host.hint, "model hint");
  }
  {
    // Advertised pairing mode a moment ago: the first refusal is retried once, the second one ends the run.
    Rig r;
    r.task.start();
    r.task.on_shelly_adv_flags(0x0010);
    const int connects = r.link.count("request_connection");
    r.task.on_disconnected(r.host, false);
    CHECK(r.host.abort_reason.empty() && r.task.phase() == ProvPhase::BOND, "the first refusal does not end the run");
    CHECK(r.link.count("request_connection") == connects + 1 && r.link.count("delete_bond") == 2,
          "it deletes the bond and connects again");
    r.task.on_disconnected(r.host, false);
    CHECK(r.host.abort_reason == "the device refused to bond", "flag set: %s", r.host.abort_reason.c_str());
    CHECK(r.host.abort_hint.find("factory reset") != std::string::npos, "hint: %s", r.host.abort_hint.c_str());
  }
  {
    // The flag was seen before the run started (global pair button, device first): it counts, and so does the retry.
    Rig r;
    r.task.on_shelly_adv_flags(0x0010);
    set_clock(2000);
    r.task.start();
    r.task.on_disconnected(r.host, false);
    CHECK(r.host.abort_reason.empty(), "retried although the flag came before start()");
    r.task.on_disconnected(r.host, false);
    CHECK(r.host.abort_reason == "the device refused to bond", "and then: %s", r.host.abort_reason.c_str());
  }
  {
    // An old flag does not earn a retry.
    Rig r;
    r.task.on_shelly_adv_flags(0x0010);
    set_clock(1000 + PAIRING_MODE_FRESH_MS + 1);
    r.task.start();
    r.task.on_disconnected(r.host, false);
    CHECK(!r.host.abort_reason.empty(), "no retry on a stale flag");
  }
}

static void test_disconnect_while_waiting_is_not_a_failed_bond() {
  Rig r;
  r.host.profile_data = sbdw_profile();
  r.task.start();  // waiting for pairing mode
  r.task.on_disconnected(r.host, false);
  CHECK(r.task.phase() == ProvPhase::BOND && r.host.abort_reason.empty(), "the wait survives a stray disconnect");
  CHECK(r.timers.has("prov_pairing_mode_timeout"), "and keeps its timeout");
}

// --- RC4 / RC ZB: a gate on the first sign of life --------------------------------------------------------

static const ProvisioningGate &test_gate() {
  static const ProvisioningGate gate{"HOLD A BUTTON ON THE REMOTE NOW", "HOLD A BUTTON", "line one", "line two",
                                     "gate_press_timeout"};
  return gate;
}

static ProvisioningProfile gated_profile() {
  ProvisioningProfile p;
  p.gate = &test_gate();
  return p;
}

static void test_gate_run() {
  Rig r;
  r.host.profile_data = gated_profile();
  r.task.start();
  CHECK(r.task.waiting_for_gate() && r.task.phase() == ProvPhase::BOND, "waits at the gate");
  CHECK(r.link.count("delete_bond") == 1 && r.link.count("pairing_started") == 1, "clean start");
  CHECK(r.link.count("request_connection") == 0, "no connection yet");
  CHECK(r.host.said_has("action:HOLD A BUTTON ON THE REMOTE NOW:1"), "the model's headline");
  CHECK(r.host.last_status() == "Put the device into pairing mode", "status: %s", r.host.last_status().c_str());
  CHECK(r.timers.has("gate_press_timeout") && r.timers.size() == 2, "the gate timer and the watchdog");
}

static void test_gate_ignores_button_activity() {
  // The remote needs ~10 s of holding to enter pairing mode; connecting at the first press is too early.
  Rig r;
  r.host.profile_data = gated_profile();
  r.task.start();
  r.timers.advance(8000);
  CHECK(r.task.waiting_for_gate() && r.link.count("request_connection") == 0, "still waiting after 8 s, no fallback");
}

static void test_gate_timeout() {
  {
    Rig r;
    r.host.profile_data = gated_profile();
    r.task.start();
    r.task.on_shelly_adv_flags(0x0001);  // heard, never in pairing mode
    r.timers.advance(PROV_PAIRING_MODE_TIMEOUT_MS);
    CHECK(r.host.abort_reason == "the remote never entered pairing mode", "reason: %s", r.host.abort_reason.c_str());
    CHECK(r.host.abort_hint == r.host.hint, "the model's hint");
  }
  {
    Rig r;
    r.host.profile_data = gated_profile();
    r.task.start();
    r.timers.advance(PROV_PAIRING_MODE_TIMEOUT_MS);
    CHECK(r.host.abort_reason.find("no advertisement from this device") != std::string::npos, "never heard: %s",
          r.host.abort_reason.c_str());
  }
}

static void test_gate_released_by_pairing_flag() {
  Rig r;
  r.host.profile_data = gated_profile();
  r.task.start();
  CHECK(r.task.waiting_for_gate(), "waits at the gate");
  r.task.on_shelly_adv_flags(0x0001);
  CHECK(r.task.waiting_for_gate() && r.link.count("request_connection") == 0, "a frame without the flag changes nothing");
  r.task.on_shelly_adv_flags(0x0011);
  CHECK(!r.task.waiting_for_gate() && r.link.count("request_connection") == 1,
        "the pairing flag releases the gate at once: the device is connectable now");
  CHECK(!r.timers.has("gate_press_timeout"), "the gate timer is gone");
  CHECK(r.host.said_has("step:2:pairing mode detected, bonding"), "step 2 narrated");
}

static void test_connect_failed_in_bond() {
  Rig r;
  r.task.start();
  const int connects = r.link.count("request_connection");
  r.task.on_connect_failed();
  CHECK(r.link.count("request_connection") == connects + 1 && r.host.abort_reason.empty(),
        "the first connect failure is retried");
  r.task.on_connect_failed();
  CHECK(r.host.abort_reason.find("could not be reached") != std::string::npos, "then the run ends: %s",
        r.host.abort_reason.c_str());
  CHECK(r.task.phase() == ProvPhase::NONE, "and is over");

  // While the run waits for the user at a gate there is no connection attempt that could fail.
  Rig g;
  g.host.profile_data = gated_profile();
  g.task.start();
  g.task.on_connect_failed();
  CHECK(g.host.abort_reason.empty() && g.task.waiting_for_gate(), "a stray failure does not end a gate wait");

  // The later phases wait for the next advertisement by themselves.
  Rig w;
  bond_and_write(w);
  w.task.on_connect_failed();
  CHECK(w.host.abort_reason.empty() && w.task.phase() == ProvPhase::WRITE_PASSKEY, "not handled after the bond");
}

static void test_gate_status_19_and_disconnect() {
  Rig r;
  r.host.profile_data = gated_profile();
  r.task.start();
  r.task.on_shelly_adv_flags(0x0011);
  r.task.on_connected(r.host);
  CHECK(r.task.phase() == ProvPhase::WRITE_PASSKEY, "bonded");
  CHECK(r.task.on_status_19(r.host), "a gated model drops the link by itself around the passkey write");
  r.task.end_gate_after_disconnect();
  CHECK(!r.task.waiting_for_gate(), "the gate is over");

  Rig nogate;
  nogate.task.start();
  nogate.task.on_connected(nogate.host);
  CHECK(!nogate.task.on_status_19(nogate.host), "without a gate a status 19 in WRITE_PASSKEY is a real failure");
}

int main() {
  test_default_run();
  test_model_takes_over_after_key();
  test_is_zero_key();
  test_start_twice();
  test_key_stays_zero();
  test_zero_key_on_model_without_encryption();
  test_key_read_failures();
  test_passkey_without_response();
  test_watchdog();
  test_status_19();
  test_pairing_mode_wait();
  test_pairing_mode_already_active();
  test_pairing_mode_timeouts();
  test_press_gate_of_the_passkey();
  test_press_gate_timeout();
  test_kicked_key_read();
  test_bond_failures();
  test_disconnect_while_waiting_is_not_a_failed_bond();
  test_gate_run();
  test_gate_ignores_button_activity();
  test_gate_timeout();
  test_gate_released_by_pairing_flag();
  test_connect_failed_in_bond();
  test_gate_status_19_and_disconnect();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
