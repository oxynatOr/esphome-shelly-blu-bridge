// Host test for the Shelly BLU Door/Window Outdoor ZB (SBDW-302C) and Mini ZB (SBDW-203C): their BTHome frames and the table of the settings.
//
// The plain vectors are real advertisements from the onboarding captures and app logs (BTHome payload after the 0xD2 0xFC UUID),
// except where a comment says synthetic. The encrypted vector is synthetic: dummy key and MAC, generated with an
// independent AES-CCM implementation, so no device secret lives in the repository.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../../components/shelly_blu_bridge/bthome_parser.h"
#include "../../../components/shelly_blu_door_window_zb/door_window_zb_settings.h"

using namespace esphome::shelly_blu_bridge;
using namespace esphome::shelly_blu_door_window_zb;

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

static std::vector<uint8_t> hex(const char *s) {
  std::vector<uint8_t> out;
  for (; s[0] && s[1]; s += 2) {
    unsigned v = 0;
    std::sscanf(s, "%2x", &v);
    out.push_back((uint8_t) v);
  }
  return out;
}

static BtHomeData parse_plain(const char *h) {
  auto v = hex(h);
  return BtHomeParser::parse(v.data(), (uint16_t) v.size());
}

static void test_frames() {
  // Button press, closed. This model has no light sensor: no lux and no light level.
  BtHomeData d = parse_plain("40000501642d003a013f0000");
  CHECK(d.valid && d.packet_id == 5 && d.battery == 100, "pid/battery");
  CHECK(d.has_window && !d.window_open, "closed");
  CHECK(d.has_button_event && d.button_event == 0x01, "button press");
  CHECK(d.rotation_count == 1 && d.rotation[0] == 0.0f, "angle");
  CHECK(!d.has_light_level && std::isnan(d.illuminance), "no light");

  // Pairing mode: packet id only. It says nothing about the window.
  d = parse_plain("400003");
  CHECK(d.valid && d.has_packet_id && !d.has_window && d.rotation_count == 0 && !d.has_button_event, "pairing frame");

  // Mini ZB: the same press frame with the light level at the end (from the app log)
  d = parse_plain("40000401642d003a013f00006401");
  CHECK(d.valid && d.packet_id == 4 && d.battery == 100 && d.has_window && !d.window_open, "Mini: pid/battery/closed");
  CHECK(d.has_button_event && d.button_event == 0x01 && d.rotation_count == 1, "Mini: button press and angle");
  CHECK(d.has_light_level && d.light_level == 1, "Mini: light level %u", d.light_level);
  CHECK(std::string(light_level_to_str(0)) == "dark" && std::string(light_level_to_str(1)) == "twilight" &&
            std::string(light_level_to_str(2)) == "bright" && light_level_to_str(3) == nullptr,
        "light level names");

  // Synthetic: open, tilted by -12.5 degrees
  d = parse_plain("40000601642d013f83ff");
  CHECK(d.has_window && d.window_open, "open");
  CHECK(d.rotation_count == 1 && std::fabs(d.rotation[0] + 12.5f) < 0.01f, "angle %f", d.rotation[0]);

  // Synthetic: device id frame, type 0x0021, firmware 1.2.19
  d = parse_plain("4000010164f02100f2130201");
  CHECK(d.has_device_type && d.device_type_id == 0x0021, "device type 0x%04X", d.device_type_id);
  CHECK(d.has_firmware && d.firmware_three_part && d.firmware[0] == 1 && d.firmware[1] == 2 && d.firmware[2] == 19,
        "firmware");

  // Synthetic: objects without their data
  d = parse_plain("4000012d");
  CHECK(!d.has_window, "truncated window");
  d = parse_plain("4000012d013f00");
  CHECK(d.has_window && d.window_open && d.rotation_count == 0, "truncated angle");
}

static void test_encrypted() {
  static const uint8_t KEY[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                  0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  // MAC AA:BB:CC:00:00:21, little endian as the bridge hands it over
  static const uint8_t MAC_LE[6] = {0x21, 0x00, 0x00, 0xCC, 0xBB, 0xAA};
  auto v = hex("4142db709975e8b9f75a05000000401fa385");
  BtHomeData d = BtHomeParser::parse(v.data(), (uint16_t) v.size(), MAC_LE, KEY);
  CHECK(d.valid && d.encrypted && !d.mic_failed, "encrypted frame did not decode");
  CHECK(d.packet_id == 7 && d.battery == 95 && d.counter == 5, "pid/battery/counter");
  CHECK(d.has_window && d.window_open && std::fabs(d.rotation[0] - 27.0f) < 0.01f, "window/angle");
}

// Text form of a UUID in NimBLE byte order
static std::string uuid_text(const uint8_t le[16]) {
  std::string s;
  char b[3];
  for (int i = 15; i >= 0; i--) {
    std::snprintf(b, sizeof(b), "%02x", le[i]);
    s += b;
    if (i == 12 || i == 10 || i == 8 || i == 6)
      s += '-';
  }
  return s;
}

static void test_settings() {
  CHECK(SETTING_COUNT == 4, "every setting is covered");
  const uint8_t angle = find_setting("angle_threshold");
  const uint8_t zigbee = find_setting("zigbee_switch");
  CHECK(angle != SETTING_NONE && zigbee != SETTING_NONE, "settings not found");
  if (angle == SETTING_NONE || zigbee == SETTING_NONE)
    return;
  CHECK(uuid_text(SETTINGS[angle].uuid_le) == "86e7cc43-19f4-4f38-b5ad-1ae586237e2a", "angle uuid");
  CHECK(uuid_text(SETTINGS[zigbee].uuid_le) == "68348d04-f62c-435d-b075-cc54b9f049cc", "zigbee uuid");
  const uint8_t dark = find_setting("dark_threshold");
  const uint8_t bright = find_setting("bright_threshold");
  CHECK(dark != SETTING_NONE && bright != SETTING_NONE, "light thresholds not found");
  if (dark == SETTING_NONE || bright == SETTING_NONE)
    return;
  CHECK(uuid_text(SETTINGS[dark].uuid_le) == "c1a32099-32e8-42d8-99bb-b90ce4abe841", "dark uuid");
  CHECK(uuid_text(SETTINGS[bright].uuid_le) == "c1a32099-32e8-42d8-99bb-b90ce4abe842", "bright uuid");
  CHECK(!SETTINGS[angle].needs_light && !SETTINGS[zigbee].needs_light && SETTINGS[dark].needs_light &&
            SETTINGS[bright].needs_light,
        "only the light thresholds need a light sensor");
  // The log line of a session prints the values by index.
  CHECK(angle == 0 && zigbee == 1 && dark == 2 && bright == 3, "order of the table");
  CHECK(find_setting("nope") == SETTING_NONE, "unknown setting");

  // The bytes the official app wrote and read in the capture
  uint8_t out[2];
  CHECK(encode_setting(SETTINGS[angle], 4, out) == 2 && out[0] == 0x04 && out[1] == 0x00, "angle threshold 4");
  CHECK(encode_setting(SETTINGS[zigbee], 1, out) == 1 && out[0] == 1, "zigbee on");
  uint16_t value = 0;
  const uint8_t one[2] = {0x01, 0x00};
  CHECK(decode_setting(SETTINGS[angle], one, 2, value) && value == 1, "read back 1, got %u", value);
  CHECK(!decode_setting(SETTINGS[angle], one, 1, value), "one byte is too short for a uint16");
  CHECK(!decode_setting(SETTINGS[zigbee], one, 2, value), "two bytes are too long for a uint8");
  CHECK(!decode_setting(SETTINGS[zigbee], nullptr, 0, value), "no data");
}

int main() {
  std::printf("Door/Window ZB host test (SBDW-302C, SBDW-203C)\n");
  test_frames();
  test_encrypted();
  test_settings();
  std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
