// Host test for BtHomeParser against the captured Shelly BLU Door/Window vectors.
//
// Acceptance criteria from local/_logs/Shelly BLU Door Window/SPEC.md section 12.5:
//   1. every captured payload decodes identically to bthome_sbdw.py (incl. encrypted)
//   2. wrong bindkey -> no publish, MIC failure reported, no crash
//   3. counter rollback (1789587031 -> 0 after reboot) does NOT drop packets
//   4. 0x3A FE and 0x3A 80 both count as hold
//   5. a burst of identical packets yields exactly one publish
//   6. unencrypted operation works without a bindkey
//
// Build: tests/host/bthome/run_tests.ps1

#include <cmath>
#include <cstdio>
#include <cstring>

#include "../../../components/shelly_blu_bridge/bthome_parser.h"
#include "sbdw_vectors.h"

using esphome::shelly_blu_bridge::BtHomeData;
using esphome::shelly_blu_bridge::BtHomeParser;
using esphome::shelly_blu_bridge::bthome_is_hold_event;
using esphome::shelly_blu_bridge::bthome_is_new_packet_id;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, ...)                             \
  do {                                               \
    g_checks++;                                      \
    if (!(cond)) {                                   \
      g_failures++;                                  \
      std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      std::printf(__VA_ARGS__);                      \
      std::printf("\n");                             \
    }                                                \
  } while (0)

static bool close_enough(float a, float b) { return std::fabs(a - b) < 0.005f; }

// --------------------------------------------------------------------------
// 1 + 6: all captured vectors decode like the reference decoder
// --------------------------------------------------------------------------
static void test_vectors() {
  int encrypted_seen = 0;
  for (int i = 0; i < SBDW_VECTOR_COUNT; i++) {
    const SbdwVector &v = SBDW_VECTORS[i];
    // Unencrypted vectors are parsed WITHOUT a key — criterion 6.
    const uint8_t *key = v.encrypted ? SBDW_KEY : nullptr;
    const uint8_t *mac = v.encrypted ? SBDW_MAC_LE : nullptr;
    BtHomeData d = BtHomeParser::parse(v.payload, v.len, mac, key);

    CHECK(d.valid, "[%s] vector %d did not decode", v.ts, i);
    if (!d.valid) continue;
    if (v.encrypted) {
      encrypted_seen++;
      CHECK(d.has_counter && d.counter == v.counter, "[%s] counter %u != expected %u", v.ts,
            (unsigned) d.counter, (unsigned) v.counter);
    }

    CHECK(d.packet_id == v.packet_id, "[%s] packet_id %u != %d", v.ts, d.packet_id,
          v.packet_id);
    CHECK((int) d.battery == v.battery, "[%s] battery %d != %d", v.ts, (int) d.battery,
          v.battery);

    if (std::isnan(v.illuminance)) {
      CHECK(std::isnan(d.illuminance), "[%s] unexpected illuminance %.2f", v.ts,
            d.illuminance);
    } else {
      CHECK(close_enough(d.illuminance, v.illuminance), "[%s] illuminance %.2f != %.2f",
            v.ts, d.illuminance, v.illuminance);
    }

    if (v.window_raw < 0) {
      CHECK(!d.has_window, "[%s] unexpected window state", v.ts);
    } else {
      CHECK(d.has_window && d.window_open == (v.window_raw != 0), "[%s] window %d != %d",
            v.ts, d.window_open ? 1 : 0, v.window_raw);
    }

    if (std::isnan(v.rotation)) {
      CHECK(d.rotation_count == 0, "[%s] unexpected rotation %.1f", v.ts, d.rotation[0]);
    } else {
      CHECK(d.rotation_count == 1 && close_enough(d.rotation[0], v.rotation),
            "[%s] rotation %.1f != %.1f", v.ts, d.rotation[0], v.rotation);
    }

    if (v.button_raw < 0) {
      CHECK(!d.has_button_event, "[%s] unexpected button event 0x%02X", v.ts,
            d.button_event);
    } else {
      CHECK(d.has_button_event && d.button_event == (uint8_t) v.button_raw,
            "[%s] button 0x%02X != 0x%02X", v.ts, d.button_event, v.button_raw);
    }

    if (v.device_type_id < 0) {
      CHECK(!d.has_device_type, "[%s] unexpected device type 0x%04X", v.ts,
            d.device_type_id);
    } else {
      CHECK(d.has_device_type && d.device_type_id == (uint16_t) v.device_type_id,
            "[%s] device type 0x%04X != 0x%04X", v.ts, d.device_type_id, v.device_type_id);
    }

    if (v.firmware == nullptr) {
      CHECK(!d.has_firmware, "[%s] unexpected firmware", v.ts);
    } else {
      char fw[24];
      std::snprintf(fw, sizeof(fw), "%u.%u.%u.%u", d.firmware[0], d.firmware[1],
                    d.firmware[2], d.firmware[3]);
      CHECK(d.has_firmware && std::strcmp(fw, v.firmware) == 0, "[%s] firmware %s != %s",
            v.ts, fw, v.firmware);
    }
  }
  std::printf("  vectors: %d total, %d encrypted\n", SBDW_VECTOR_COUNT, encrypted_seen);
  CHECK(encrypted_seen == 11, "expected 11 encrypted vectors, decoded %d", encrypted_seen);
}

// --------------------------------------------------------------------------
// 2: wrong bindkey -> MIC failure, nothing published, no crash
// --------------------------------------------------------------------------
static void test_wrong_key() {
  uint8_t bad_key[16];
  std::memcpy(bad_key, SBDW_KEY, 16);
  bad_key[0] ^= 0xFF;

  int mic_failures = 0;
  int published = 0;
  for (int i = 0; i < SBDW_VECTOR_COUNT; i++) {
    const SbdwVector &v = SBDW_VECTORS[i];
    if (!v.encrypted) continue;
    BtHomeData d = BtHomeParser::parse(v.payload, v.len, SBDW_MAC_LE, bad_key);
    if (d.valid) published++;
    if (d.mic_failed) mic_failures++;
  }
  CHECK(published == 0, "wrong key published %d packets", published);
  CHECK(mic_failures == 11, "wrong key reported %d MIC failures, expected 11", mic_failures);

  // A wrong MAC must fail the same way (the MAC is part of the nonce).
  uint8_t bad_mac[6];
  std::memcpy(bad_mac, SBDW_MAC_LE, 6);
  bad_mac[0] ^= 0xFF;
  for (int i = 0; i < SBDW_VECTOR_COUNT; i++) {
    const SbdwVector &v = SBDW_VECTORS[i];
    if (!v.encrypted) continue;
    BtHomeData d = BtHomeParser::parse(v.payload, v.len, bad_mac, SBDW_KEY);
    CHECK(!d.valid && d.mic_failed, "[%s] wrong MAC decoded anyway", v.ts);
    break;
  }

  // Encrypted payload but no key configured: reject, do not crash.
  for (int i = 0; i < SBDW_VECTOR_COUNT; i++) {
    const SbdwVector &v = SBDW_VECTORS[i];
    if (!v.encrypted) continue;
    BtHomeData d = BtHomeParser::parse(v.payload, v.len, SBDW_MAC_LE, nullptr);
    CHECK(!d.valid, "[%s] encrypted payload decoded without a key", v.ts);
    break;
  }
}

// --------------------------------------------------------------------------
// truncated / malformed input
// --------------------------------------------------------------------------
static void test_truncated() {
  const SbdwVector &plain = SBDW_VECTORS[0];
  for (uint16_t len = 0; len < plain.len; len++) {
    BtHomeData d = BtHomeParser::parse(plain.payload, len);
    (void) d;  // must not crash or read out of bounds
  }
  CHECK(!BtHomeParser::parse(plain.payload, 1).valid, "1-byte payload accepted");

  // Encrypted frame shorter than dev_info + counter + MIC
  const uint8_t short_enc[] = {0x45, 0x00, 0x00, 0x00, 0x00, 0x00};
  CHECK(!BtHomeParser::parse(short_enc, sizeof(short_enc), SBDW_MAC_LE, SBDW_KEY).valid,
        "truncated encrypted frame accepted");

  // Wrong BTHome version (v1 in the device-info byte)
  const uint8_t v1[] = {0x24, 0x00, 0x01};
  CHECK(!BtHomeParser::parse(v1, sizeof(v1)).valid, "BTHome v1 frame accepted");
}

// --------------------------------------------------------------------------
// unknown object ids must not desynchronise the object list
// --------------------------------------------------------------------------
static void test_unknown_objects() {
  // 0x04 pressure (uint24) is in the length table but not decoded: the parser must
  // skip its 3 bytes and still find the window object behind it.
  const uint8_t with_pressure[] = {0x44, 0x00, 0x2A, 0x04, 0x01, 0x02, 0x03, 0x2D, 0x01};
  BtHomeData d = BtHomeParser::parse(with_pressure, sizeof(with_pressure));
  CHECK(d.valid && d.packet_id == 0x2A, "packet id lost in front of unknown object");
  CHECK(d.has_window && d.window_open, "window object lost behind 0x04");

  // 0x50 timestamp (uint32) — same, but 4 bytes.
  const uint8_t with_ts[] = {0x44, 0x50, 0x01, 0x02, 0x03, 0x04, 0x2D, 0x00};
  d = BtHomeParser::parse(with_ts, sizeof(with_ts));
  CHECK(d.has_window && !d.window_open, "window object lost behind 0x50");

  // Truly unknown id -> parsing stops there instead of guessing a length.
  const uint8_t with_unknown[] = {0x44, 0x00, 0x07, 0xAB, 0x01, 0x2D, 0x01};
  d = BtHomeParser::parse(with_unknown, sizeof(with_unknown));
  CHECK(d.valid && d.packet_id == 0x07, "data before an unknown id was dropped");
  CHECK(!d.has_window, "parser guessed a length for unknown id 0xAB");
}

// --------------------------------------------------------------------------
// 3: counter rollback after reboot must not drop packets
// --------------------------------------------------------------------------
static void test_counter_rollback() {
  // The capture contains exactly this sequence: a wall-clock counter, then 0 and small
  // uptime values after the device rebooted. All of them must decode.
  uint32_t highest = 0;
  int after_rollback = 0;
  for (int i = 0; i < SBDW_VECTOR_COUNT; i++) {
    const SbdwVector &v = SBDW_VECTORS[i];
    if (!v.encrypted) continue;
    BtHomeData d = BtHomeParser::parse(v.payload, v.len, SBDW_MAC_LE, SBDW_KEY);
    CHECK(d.valid, "[%s] encrypted packet rejected", v.ts);
    if (highest > 1000000000u && d.counter < highest) after_rollback++;
    if (d.counter > highest) highest = d.counter;
  }
  CHECK(after_rollback > 0, "capture should contain packets after a counter rollback");
  std::printf("  counter rollback: %d packets accepted after the counter went backwards\n",
              after_rollback);
}

// --------------------------------------------------------------------------
// 4: both hold encodings
// --------------------------------------------------------------------------
static void test_hold_encodings() {
  CHECK(bthome_is_hold_event(0xFE), "0xFE (FW < 1.0.20) not recognised as hold");
  CHECK(bthome_is_hold_event(0x80), "0x80 (FW >= 1.0.20) not recognised as hold");
  CHECK(!bthome_is_hold_event(0x01), "press 0x01 misread as hold");
  CHECK(!bthome_is_hold_event(0x00), "none 0x00 misread as hold");

  int legacy_hold = 0, press = 0;
  for (int i = 0; i < SBDW_VECTOR_COUNT; i++) {
    const SbdwVector &v = SBDW_VECTORS[i];
    if (v.button_raw == 0xFE) legacy_hold++;
    if (v.button_raw == 0x01) press++;
  }
  CHECK(legacy_hold > 0 && press > 0,
        "capture should contain both a legacy hold and a press (%d/%d)", legacy_hold, press);
}

// --------------------------------------------------------------------------
// 5: a burst of identical packets yields exactly one publish
// --------------------------------------------------------------------------
static void test_dedupe() {
  const SbdwVector &v = SBDW_VECTORS[0];
  bool has_last = false;
  uint8_t last = 0;
  int publishes = 0;
  for (int rep = 0; rep < 5; rep++) {
    BtHomeData d = BtHomeParser::parse(v.payload, v.len);
    if (bthome_is_new_packet_id(has_last, last, d.packet_id)) {
      publishes++;
      last = d.packet_id;
      has_last = true;
    }
  }
  CHECK(publishes == 1, "burst of 5 identical packets produced %d publishes", publishes);

  // Gaps and the 0xFF -> 0x00 wrap are normal and must still publish.
  CHECK(bthome_is_new_packet_id(true, 0xFF, 0x00), "0xFF -> 0x00 wrap suppressed");
  CHECK(bthome_is_new_packet_id(true, 10, 40), "packet id gap suppressed");
  CHECK(bthome_is_new_packet_id(true, 40, 10), "counter restart after reboot suppressed");
}

int main() {
  std::printf("BtHomeParser host test (SBDW-002C vectors)\n");
  test_vectors();
  test_wrong_key();
  test_truncated();
  test_unknown_objects();
  test_counter_rollback();
  test_hold_encodings();
  test_dedupe();

  std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks,
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
