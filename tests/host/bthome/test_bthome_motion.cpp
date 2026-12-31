// Host test for the Shelly BLU Motion ZB (SBMO-103Z): its BTHome frames and the table of its settings.
//
// The plain vectors are real advertisements from the onboarding capture (BTHome payload after the 0xD2 0xFC UUID),
// except where a comment says synthetic. The encrypted vector is synthetic: dummy key and MAC, generated with an
// independent AES-CCM implementation, so no device secret lives in the repository.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../../components/shelly_blu_bridge/bthome_parser.h"
#include "../../../components/shelly_blu_motion/motion_settings.h"

using namespace esphome::shelly_blu_bridge;
using namespace esphome::shelly_blu_motion;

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
  // First frame after a boot: pid 1, battery 100, device type 0x0013, firmware 1.2.20
  BtHomeData d = parse_plain("4400010164f01300f2140201");
  CHECK(d.valid && d.packet_id == 1 && d.battery == 100, "boot frame");
  CHECK(d.has_device_type && d.device_type_id == 0x0013, "device type 0x%04X", d.device_type_id);
  CHECK(d.has_firmware && d.firmware_three_part && d.firmware[0] == 1 && d.firmware[1] == 2 && d.firmware[2] == 20,
        "firmware %u.%u.%u", d.firmware[0], d.firmware[1], d.firmware[2]);
  CHECK(!d.has_motion && !d.has_light_level, "no motion in the boot frame");

  // Motion, twilight
  d = parse_plain("440002016421016401");
  CHECK(d.valid && d.has_motion && d.motion, "motion detected");
  CHECK(d.has_light_level && d.light_level == 1, "light level %u", d.light_level);
  CHECK(!d.has_button_event, "no button in a motion frame");

  // Synthetic: motion clear, bright
  d = parse_plain("440003016421006402");
  CHECK(d.has_motion && !d.motion, "motion clear");
  CHECK(d.has_light_level && d.light_level == 2, "bright");

  // Button press, dark. It says nothing about motion, so it must not look like "clear".
  d = parse_plain("44001201643a016400");
  CHECK(d.has_button_event && d.button_event == 0x01, "button press");
  CHECK(!d.has_motion, "a button frame carries no motion");
  CHECK(d.has_light_level && d.light_level == 0, "dark is a level, not a missing one");

  // Pairing mode: packet id only
  d = parse_plain("440002");
  CHECK(d.valid && d.has_packet_id && !d.has_motion && !d.has_light_level && !d.has_button_event, "pairing frame");

  // Synthetic: objects without their data
  d = parse_plain("44000121");
  CHECK(!d.has_motion, "truncated motion");
  d = parse_plain("4400012101" "64");
  CHECK(d.has_motion && d.motion && !d.has_light_level, "truncated light level");
}

static void test_encrypted() {
  static const uint8_t KEY[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                  0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  // MAC AA:BB:CC:00:00:12, little endian as the bridge hands it over
  static const uint8_t MAC_LE[6] = {0x12, 0x00, 0x00, 0xCC, 0xBB, 0xAA};
  auto v = hex("45f2fb4e54756cc76005000000bd5d517f");
  BtHomeData d = BtHomeParser::parse(v.data(), (uint16_t) v.size(), MAC_LE, KEY);
  CHECK(d.valid && d.encrypted && !d.mic_failed, "encrypted frame did not decode");
  CHECK(d.packet_id == 7 && d.battery == 95 && d.counter == 5, "pid/battery/counter");
  CHECK(d.has_motion && d.motion && d.has_light_level && d.light_level == 2, "motion/light level");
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
  struct Want {
    const char *conf, *uuid;
    uint8_t size;
  };
  static const Want WANT[] = {
    {"hold_time", "219a1ecc-2567-4378-9dbd-0c97d10630ad", 2},
    {"motion_sensitivity", "21b5b57b-da8d-4ea4-baf8-7654a2214650", 1},
    {"led_level", "24f52308-6cc6-4065-acf0-1d4574d9ba0f", 1},
    {"dark_threshold", "c1a32099-32e8-42d8-99bb-b90ce4abe841", 2},
    {"bright_threshold", "c1a32099-32e8-42d8-99bb-b90ce4abe842", 2},
    {"zigbee_switch", "68348d04-f62c-435d-b075-cc54b9f049cc", 1},
  };
  CHECK(sizeof(WANT) / sizeof(WANT[0]) == SETTING_COUNT, "every setting is covered");
  CHECK(SETTING_COUNT <= 8, "the bit masks of the component are 8 bits wide");
  for (const Want &w : WANT) {
    const uint8_t i = find_setting(w.conf);
    CHECK(i != SETTING_NONE, "%s not found", w.conf);
    if (i == SETTING_NONE)
      continue;
    CHECK(uuid_text(SETTINGS[i].uuid_le) == w.uuid, "%s: %s", w.conf, uuid_text(SETTINGS[i].uuid_le).c_str());
    CHECK(SETTINGS[i].size == w.size, "%s size", w.conf);
  }
  CHECK(find_setting("nope") == SETTING_NONE, "unknown setting");

  // The bytes the official app wrote and read in the capture
  uint8_t out[2];
  const SettingDef &hold = SETTINGS[find_setting("hold_time")];
  CHECK(encode_setting(hold, 84, out) == 2 && out[0] == 0x54 && out[1] == 0x00, "hold time 84 s");
  const SettingDef &bright = SETTINGS[find_setting("bright_threshold")];
  CHECK(encode_setting(bright, 1000, out) == 2 && out[0] == 0xe8 && out[1] == 0x03, "bright threshold 1000");
  const SettingDef &led = SETTINGS[find_setting("led_level")];
  CHECK(encode_setting(led, 2, out) == 1 && out[0] == 2, "led level high");

  uint16_t value = 0;
  const uint8_t f401[2] = {0xf4, 0x01};
  CHECK(decode_setting(bright, f401, 2, value) && value == 500, "read back 500, got %u", value);
  CHECK(!decode_setting(bright, f401, 1, value), "one byte is too short for a uint16");
  CHECK(!decode_setting(led, f401, 2, value), "two bytes are too long for a uint8");
  // The first bytes of a characteristic declaration, which a mixed-up read once returned as hold_time 13326.
  const uint8_t declaration[19] = {0x0e, 0x34, 0x00, 0x42, 0xe8};
  CHECK(!decode_setting(bright, declaration, sizeof(declaration), value), "a declaration is not a value");
  CHECK(decode_setting(led, f401, 1, value) && value == 0xf4, "a uint8 takes one byte only");
  CHECK(!decode_setting(led, nullptr, 0, value), "no data");

  CHECK(std::strcmp(light_level_to_str(0), "dark") == 0 && std::strcmp(light_level_to_str(1), "twilight") == 0 &&
            std::strcmp(light_level_to_str(2), "bright") == 0 && light_level_to_str(3) == nullptr,
        "light level names");
}

int main() {
  std::printf("Motion ZB host test (SBMO-103Z)\n");
  test_frames();
  test_encrypted();
  test_settings();
  std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
