// Host test for BtHomeParser against the Shelly BLU H&T ZB (SBHT-203C).
//
// The plain vectors are real advertisements from the onboarding capture (BTHome payload after
// the 0xD2 0xFC UUID). The encrypted vector is synthetic: dummy key and MAC, generated with an
// independent AES-CCM implementation, so no device secret lives in the repository.
//
// Build: tests/host/bthome/run_tests.ps1 or .sh

#include <cmath>
#include <cstdio>
#include <vector>

#include "../../../components/shelly_blu_bridge/bthome_parser.h"

using esphome::shelly_blu_bridge::BtHomeData;
using esphome::shelly_blu_bridge::BtHomeParser;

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

static bool close_to(float a, float b) { return std::fabs(a - b) < 0.001f; }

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

static void test_first_frame_after_boot() {
  // pid 1, battery 100, humidity 40 %, 27.5 degC, device type 0x0011, firmware 1.1.4
  BtHomeData d = parse_plain("40000101642e28451301f01100f2040101");
  CHECK(d.valid, "frame did not decode");
  CHECK(d.packet_id == 1, "packet id %u", d.packet_id);
  CHECK(close_to(d.battery, 100), "battery");
  CHECK(close_to(d.humidity, 40), "humidity %f", d.humidity);
  CHECK(close_to(d.temperature, 27.5f), "temperature %f", d.temperature);
  CHECK(d.has_device_type && d.device_type_id == 0x0011, "device type");
  CHECK(d.has_firmware && d.firmware_three_part, "firmware flag");
  CHECK(d.firmware[0] == 1 && d.firmware[1] == 1 && d.firmware[2] == 4, "firmware %u.%u.%u",
        d.firmware[0], d.firmware[1], d.firmware[2]);
  CHECK(!d.has_button_event, "no button in the boot frame");

  d = parse_plain("40000101642e1e452401f01100f20c0201");
  CHECK(d.firmware[0] == 1 && d.firmware[1] == 2 && d.firmware[2] == 12, "firmware 1.2.12");
  CHECK(close_to(d.temperature, 29.2f) && close_to(d.humidity, 30), "values of the 1.2.12 frame");
}

static void test_button_frame() {
  BtHomeData d = parse_plain("40000201642e283a01451a01");
  CHECK(d.valid && d.packet_id == 2, "frame did not decode");
  CHECK(d.has_button_event && d.button_event == 0x01, "button press");
  CHECK(close_to(d.temperature, 28.2f) && close_to(d.humidity, 40), "temperature/humidity");
  CHECK(!d.has_firmware && !d.has_device_type, "no id objects");
}

static void test_negative_temperature() {
  // 0x45 sint16: 0xFF9C = -100 -> -10.0 degC
  auto v = hex("400009" "45" "9cff" "2e32");
  BtHomeData d = BtHomeParser::parse(v.data(), (uint16_t) v.size());
  CHECK(d.valid && close_to(d.temperature, -10.0f) && close_to(d.humidity, 50), "negative temperature");
}

static void test_humidity_u16_and_temp_001() {
  // 0x02 temperature x0.01, 0x03 humidity x0.01
  auto v = hex("40000a" "02" "c409" "03" "9213");
  BtHomeData d = BtHomeParser::parse(v.data(), (uint16_t) v.size());
  CHECK(d.valid && close_to(d.temperature, 25.0f) && close_to(d.humidity, 50.1f), "0x02/0x03 objects");
}

static void test_encrypted() {
  static const uint8_t KEY[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                  0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  // MAC AA:BB:CC:00:00:11, little endian as the bridge hands it over
  static const uint8_t MAC_LE[6] = {0x11, 0x00, 0x00, 0xCC, 0xBB, 0xAA};
  auto v = hex("41cf041136d550df13821f3e05000000e2f80808");
  BtHomeData d = BtHomeParser::parse(v.data(), (uint16_t) v.size(), MAC_LE, KEY);
  CHECK(d.valid && !d.mic_failed, "encrypted frame did not decode");
  CHECK(d.has_counter && d.counter == 5, "counter");
  CHECK(d.packet_id == 7 && close_to(d.battery, 95), "pid/battery");
  CHECK(close_to(d.humidity, 45) && close_to(d.temperature, 25.1f), "humidity %f temperature %f", d.humidity,
        d.temperature);
  CHECK(d.has_button_event && d.button_event == 1, "button");

  static const uint8_t WRONG[16] = {1};
  d = BtHomeParser::parse(v.data(), (uint16_t) v.size(), MAC_LE, WRONG);
  CHECK(!d.valid && d.mic_failed, "wrong key must report a MIC failure");
}

static void test_truncated_objects() {
  // temperature object cut short: must not crash and must not invent a value
  auto v = hex("400001" "45" "1a");
  BtHomeData d = BtHomeParser::parse(v.data(), (uint16_t) v.size());
  CHECK(std::isnan(d.temperature), "truncated temperature");
  v = hex("4000012e");
  d = BtHomeParser::parse(v.data(), (uint16_t) v.size());
  CHECK(std::isnan(d.humidity), "truncated humidity");
}

static void test_packet_id_presence() {
  // A frame without the 0x00 object has no id: a caller must not dedupe it as "id 0".
  BtHomeData d = parse_plain("40" "2e28");
  CHECK(d.valid && !d.has_packet_id, "frame without a packet id");
  d = parse_plain("40" "0000" "2e28");
  CHECK(d.valid && d.has_packet_id && d.packet_id == 0, "an explicit packet id 0 is an id");
  // The object cut short in front of the end must stop the parse, not hand its tail on as an object id.
  d = parse_plain("40" "2e28" "00");
  CHECK(d.valid && !d.has_packet_id && close_to(d.humidity, 40), "packet id object without its data");
}

static void test_key_needs_encryption() {
  // Without a key a plain frame counts; with one it does not, whatever it says.
  const BtHomeData plain = parse_plain("40" "0001" "3a01");
  CHECK(plain.valid && !plain.encrypted, "plain frame");
  CHECK(bthome_is_trusted(plain, false), "plain frame without a key");
  CHECK(!bthome_is_trusted(plain, true), "plain frame although a key is set");
  BtHomeData sealed;
  sealed.encrypted = true;
  CHECK(bthome_is_trusted(sealed, true), "encrypted frame with a key");
}

// The raw object 0x54 carries its own length. Its bytes must never be read as measurements.
static void test_raw_object() {
  // Real TRV frame: pid 195, battery 100, target 22.5, current 23.4, four raw bytes
  BtHomeData d = parse_plain("4400c3016445e10045ea00540409000400");
  CHECK(d.valid && d.packet_id == 195, "packet id %u", d.packet_id);
  CHECK(close_to(d.battery, 100), "battery %f", d.battery);
  CHECK(close_to(d.target_temp, 22.5f) && close_to(d.current_temp, 23.4f), "temperatures");
  // Raw bytes that look like a battery object (01 12 = 18 %), followed by a real object
  d = parse_plain("44016454040900011245e100");
  CHECK(close_to(d.battery, 100), "battery taken from raw bytes: %f", d.battery);
  CHECK(close_to(d.temperature, 22.5f), "object after the raw one: %f", d.temperature);
  // Length past the end of the frame
  d = parse_plain("440164540901" "12");
  CHECK(close_to(d.battery, 100), "battery after a truncated raw object: %f", d.battery);
}

int main() {
  std::printf("BtHomeParser host test (SBHT-203C)\n");
  test_packet_id_presence();
  test_first_frame_after_boot();
  test_button_frame();
  test_negative_temperature();
  test_humidity_u16_and_temp_001();
  test_encrypted();
  test_key_needs_encryption();
  test_truncated_objects();
  test_raw_object();
  std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
