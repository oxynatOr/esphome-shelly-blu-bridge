// Host test of the pure parts of the bridge: the UUID tables, base64url, the RPC frame, the NVS record
// layout and the small text helpers. None of them needs ESPHome or NimBLE; the headers are included as they
// are.
//
// Build and run: tests/host/run_tests.sh

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

#include "../../components/shelly_blu_bridge/base64url.h"
#include "../../components/shelly_blu_bridge/button_state_cache.h"
#include "../../components/shelly_blu_bridge/common_format.h"
#include "../../components/shelly_blu_bridge/rpc_frame.h"
#include "../../components/shelly_blu_bridge/shelly_blu_uuids.h"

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

// "0ffb7104-860c-49ae-8989-1f946d5f6c03" -> the 16 bytes NimBLE wants: the whole text form, reversed.
static bool uuid_text_to_le(const char *text, uint8_t out[16]) {
  uint8_t be[16];
  int n = 0;
  for (const char *p = text; *p;) {
    if (*p == '-') {
      p++;
      continue;
    }
    unsigned v;
    if (std::sscanf(p, "%2x", &v) != 1 || n >= 16)
      return false;
    be[n++] = (uint8_t) v;
    p += 2;
  }
  if (n != 16)
    return false;
  for (int i = 0; i < 16; i++)
    out[i] = be[15 - i];
  return true;
}

static void check_uuid(const char *name, const char *text, const uint8_t *table) {
  uint8_t expect[16];
  CHECK(uuid_text_to_le(text, expect), "%s: bad text uuid", name);
  CHECK(std::memcmp(expect, table, 16) == 0, "%s: table is not the byte reversal of %s", name, text);
}

static void test_uuids() {
  check_uuid("passkey", "0ffb7104-860c-49ae-8989-1f946d5f6c03", UUID_PASSKEY_LE);
  check_uuid("enc_key", "eb0fb41b-af4b-4724-a6f9-974f55aba81a", UUID_ENC_KEY_LE);
  check_uuid("buzzer", "dd78bf35-7680-484e-ad86-1bc1e7738e14", UUID_BUZZER_ENABLE_LE);
  check_uuid("beacon", "cb9e957e-952d-4761-a7e1-4416494a5bfa", UUID_BEACON_MODE_LE);
  check_uuid("device_time", "d56a3410-115e-41d1-945b-3a7f189966a1", UUID_DEVICE_TIME_LE);
  check_uuid("locate", "5b026510-4088-c297-46d8-be6c736a087b", UUID_LOCATE_TRIGGER_LE);
  check_uuid("factory_reset", "b0a7e40f-2b87-49db-801c-eb3686a24bdb", UUID_FACTORY_RESET_LE);
  check_uuid("bthome_sample", "d52246df-98ac-4d21-be1b-70d5f66a5ddb", UUID_BTHOME_SAMPLE_LE);
  check_uuid("multiclick", "35c8a5e2-1cac-4b03-8386-eb6846a1776e", UUID_MULTICLICK_SPEED_LE);
}

static void test_base64url() {
  std::string out;
  CHECK(base64url_decode("", out) && out.empty(), "empty");
  CHECK(base64url_decode("Zg", out) && out == "f", "unpadded 1 byte");
  CHECK(base64url_decode("Zg==", out) && out == "f", "padded 1 byte");
  CHECK(base64url_decode("Zm8", out) && out == "fo", "2 bytes");
  CHECK(base64url_decode("Zm9v", out) && out == "foo", "3 bytes");
  CHECK(base64url_decode("Zm9vYg", out) && out == "foob", "4 bytes");
  // '-' and '_' are the url-safe forms of '+' and '/': 0xFB 0xFF 0xBF is "-_-_" in base64url.
  CHECK(base64url_decode("-_-_", out) && out.size() == 3 && (uint8_t) out[0] == 0xFB && (uint8_t) out[1] == 0xFF &&
            (uint8_t) out[2] == 0xBF,
        "url-safe alphabet");
  CHECK(!base64url_decode("Z", out), "a single character cannot be valid");
  CHECK(!base64url_decode("Zm9v!", out), "character outside the alphabet");
  const char *json = "eyJtIjoiU0JCVC0wMDJDIn0";  // {"m":"SBBT-002C"}
  CHECK(base64url_decode(json, out) && out == "{\"m\":\"SBBT-002C\"}", "json payload: %s", out.c_str());
}

static void test_rpc_frame() {
  CHECK(rpc_build_frame(7, "Shelly.GetDeviceInfo", "") ==
            "{\"id\":7,\"method\":\"Shelly.GetDeviceInfo\",\"src\":\"shelly-app\"}",
        "frame without params");
  CHECK(rpc_build_frame(8, "Wifi.SetConfig", "{\"a\":1}") ==
            "{\"id\":8,\"method\":\"Wifi.SetConfig\",\"params\":{\"a\":1},\"src\":\"shelly-app\"}",
        "frame with params");
  // Used to be cut at 255 characters, which left invalid JSON behind.
  const std::string big = "{\"v\":\"" + std::string(600, 'x') + "\"}";
  const std::string frame = rpc_build_frame(9, "M", big);
  CHECK(frame.find(big) != std::string::npos, "long params survive whole");
  const std::string rest = "{\"id\":9,\"method\":\"M\",\"params\":,\"src\":\"shelly-app\"}";
  CHECK(frame.size() == big.size() + rest.size(), "long frame length %u", (unsigned) frame.size());
}

static void test_state_cache() {
  // The record sits in NVS on nodes in the field: size and field order are a contract.
  CHECK(sizeof(ButtonStateCache) == 16, "ButtonStateCache is %u bytes, NVS expects 16",
        (unsigned) sizeof(ButtonStateCache));
  CHECK(offsetof(ButtonStateCache, magic) == 0, "magic offset");
  CHECK(offsetof(ButtonStateCache, version) == 4, "version offset");
  CHECK(offsetof(ButtonStateCache, multiclick_speed) == 5, "multiclick_speed offset");
  CHECK(offsetof(ButtonStateCache, flags) == 6, "flags offset");
  CHECK(offsetof(ButtonStateCache, max_clicks) == 7, "max_clicks offset");
  CHECK(offsetof(ButtonStateCache, status_byte) == 8, "status_byte offset");
  CHECK(offsetof(ButtonStateCache, remembered_passkey) == 12, "remembered_passkey offset");
  CHECK(BUTTON_STATE_CACHE_MAGIC == 0x53424231UL, "magic value");
  CHECK(BUTTON_STATE_CACHE_VERSION == 2, "version");
  CHECK(CACHE_FLAG_BUZZER_ENABLED == 0x01 && CACHE_FLAG_BEACON_ENABLED == 0x02, "flag bits");
}

static void test_text_helpers() {
  CHECK(json_escape("a\"b\\c\n\t") == "a\\\"b\\\\c\\n\\t", "json_escape quotes and controls");
  CHECK(json_escape(std::string(1, '\x01')) == "\\u0001", "json_escape control char");

  uint8_t mac[6];
  CHECK(parse_mac_string("AA:BB:CC:DD:EE:FF", mac) && mac[0] == 0xAA && mac[5] == 0xFF, "mac with colons");
  CHECK(parse_mac_string("aa-bb-cc-00-20-01", mac) && mac[0] == 0xAA && mac[5] == 0x01, "mac with dashes");
  CHECK(!parse_mac_string("AA:BB:CC:DD:EE", mac), "short mac");
  CHECK(!parse_mac_string("AA:BB:CC:DD:EE:FF:00", mac), "long mac");
  CHECK(!parse_mac_string("zz:BB:CC:DD:EE:FF", mac), "not hex");

  const uint8_t addr[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  CHECK(format_mac(addr) == "06:05:04:03:02:01", "format_mac little endian: %s", format_mac(addr).c_str());
  CHECK(format_mac(addr, false) == "01:02:03:04:05:06", "format_mac big endian");
  CHECK(format_mac(nullptr) == "00:00:00:00:00:00", "format_mac null");

  const uint8_t sample[7] = {0x44, 0x00, 0xE7, 0x01, 0x64, 0x3A, 0x00};
  CHECK(hex_string(sample, 7) == "4400e701643a00", "hex_string: %s", hex_string(sample, 7).c_str());
  CHECK(hex_string(sample, 0).empty(), "hex_string of nothing");

  const std::string long_s = str_sprintf("%s", std::string(400, 'y').c_str());
  CHECK(long_s.size() == 400, "str_sprintf keeps long output (%u)", (unsigned) long_s.size());
}

int main() {
  test_uuids();
  test_base64url();
  test_rpc_frame();
  test_state_cache();
  test_text_helpers();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
