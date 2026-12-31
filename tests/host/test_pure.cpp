// Host test of the pure parts of the bridge: the UUID tables, base64url, the RPC frame, the NVS record
// layout and the small text helpers. None of them needs ESPHome or NimBLE; the headers are included as they
// are.
//
// Build and run: tests/host/run_tests.sh

#include <cstddef>
#include <cstdio>
#include <functional>
#include <cstring>
#include <string>

#include "../../components/shelly_blu_bridge/base64url.h"
#include "../../components/shelly_blu_bridge/button_state_cache.h"
#include "../../components/shelly_blu_bridge/common_format.h"
#include "../../components/shelly_blu_bridge/rpc_frame.h"
#include "../../components/shelly_blu_bridge/shelly_scan_report.h"
#include "../../components/shelly_blu_bridge/shelly_blu_uuids.h"
#include "../../components/shelly_blu_trv/trv_queue.h"
#include "../../components/shelly_blu_trv/trv_settings.h"
#include "../../components/shelly_blu_trv/trv_status.h"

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

static void test_rpc_response_ok() {
  // As the TRV answered on hardware: to TRV.SetTarget, and to a TRV.SetBoost it refused.
  const std::string done = "{\"id\":19,\"src\":\"rpc\",\"dst\":\"shelly-app\",\"result\":null}";
  const std::string refused =
      "{\"id\":35,\"src\":\"rpc\",\"dst\":\"shelly-app\",\"result\":{\"code\":-102,\"message\":\"Error\"}}";
  CHECK(rpc_response_ok(done) && rpc_refused_code(done) == 0, "null result is a success");
  CHECK(!rpc_response_ok(refused) && rpc_refused_code(refused) == -102, "refusal inside the result");
  const std::string top = "{\"id\":4,\"error\":{\"code\":-114,\"message\":\"No handler\"}}";
  CHECK(!rpc_response_ok(top) && rpc_refused_code(top) == 0, "top-level error");
  CHECK(rpc_response_ok("{\"id\":5,\"result\":{\"ok\":true,\"error\":null}}"), "a key called error in a result");
  CHECK(rpc_response_ok("{\"id\":6,\"result\":{\"code\":0,\"message\":\"\"}}"), "code 0 is no refusal");
  CHECK(rpc_response_ok("{\"id\":7,\"result\":{\"id\":0,\"code\":-5}}"), "a code further in is data");
}

static void test_rpc_log_text() {
  CHECK(rpc_log_text("{\"id\":5,\"result\":null}", 120) == "{\"id\":5,\"result\":null}", "a short frame is shown whole");
  CHECK(rpc_log_text(std::string(120, 'x'), 120) == std::string(120, 'x'), "exactly the limit is not cut");
  CHECK(rpc_log_text(std::string(121, 'x'), 120) == std::string(120, 'x') + "...", "a long frame is cut");
  // An answer of Sys.GetConfig, made-up coordinates. Also when they sit behind the cut.
  const std::string loc = "\"location\":{\"lat\":12.3456,\"lon\":65.4321}}";
  for (const std::string &frame : {"{" + loc, "{\"name\":\"" + std::string(300, 'x') + "\"," + loc}) {
    const std::string shown = rpc_log_text(frame, 200);
    CHECK(shown == "(not shown, contains the location)", "the location is hidden: %s", shown.c_str());
  }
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

static const char *scan_model_name(uint16_t id) { return id == 0x0002 ? "Shelly BLU Door/Window" : nullptr; }
static bool scan_configured(const uint8_t *mac) { return mac[5] == 0x02; }

static void test_scan_report() {
  ShellyScanReport r;
  const uint8_t dw[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x20, 0x02};
  const uint8_t bulb[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x20, 0x03};
  const uint8_t other[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

  CHECK(!r.feed(dw, -60, true, true, 2, true, 0, nullptr, 0), "an inactive report takes nothing");
  r.start();
  CHECK(r.feed(dw, -70, true, true, 0x0002, true, 0x0001, nullptr, 0), "manufacturer data is a Shelly device");
  CHECK(r.feed(dw, -55, false, false, 0, false, 0, "SBDW-002C", 9), "the same device again, with a name");
  CHECK(r.count() == 1 && r.entry(0).rssi == -55, "one entry, the strongest signal: %d", (int) r.entry(0).rssi);
  CHECK(std::strcmp(r.entry(0).name, "SBDW-002C") == 0, "name kept");
  CHECK(r.feed(bulb, -42, false, false, 0, false, 0, "ShellyColorBlbG3-AABBCC002001", 29), "a Gen3 name counts");
  CHECK(!r.feed(other, -30, false, false, 0, false, 0, "JBL Flip", 8), "any other device does not");
  CHECK(!r.feed(other, -30, false, false, 0, false, 0, nullptr, 0), "no data at all does not");
  CHECK(r.count() == 2, "two Shelly devices: %u", (unsigned) r.count());

  CHECK(ShellyScanReport::is_shelly_name("SBBT-002C", 9), "BLU name");
  CHECK(ShellyScanReport::is_shelly_name("Shelly", 6), "bare Shelly");
  CHECK(!ShellyScanReport::is_shelly_name("SBX", 3), "too short");
  CHECK(!ShellyScanReport::is_shelly_name("sbdw-1", 6), "lower case is not a Shelly name");

  const std::string text = r.format(scan_model_name, scan_configured);
  CHECK(text == "AA:BB:CC:00:20:03  ShellyColorBlbG3-AABBCC002001  -42 dBm\n"
                "AA:BB:CC:00:20:02  Shelly BLU Door/Window  -55 dBm  configured",
        "report, strongest first:\n%s", text.c_str());

  // Pairing mode flag and an unknown model
  ShellyScanReport p;
  p.start();
  const uint8_t unk[6] = {1, 2, 3, 4, 5, 6};
  p.feed(unk, -80, true, true, 0x00FF, true, 0x0010, nullptr, 0);
  CHECK(p.format(scan_model_name, scan_configured) == "01:02:03:04:05:06  Shelly model 0x00FF  -80 dBm  pairing mode",
        "unknown model, pairing mode: %s", p.format(scan_model_name, scan_configured).c_str());

  // More devices than room: counted, and a length limit cuts whole lines
  ShellyScanReport many;
  many.start();
  for (int i = 0; i < 30; i++) {
    const uint8_t m[6] = {0, 0, 0, 0, 0, (uint8_t) i};
    many.feed(m, -50 - i, true, false, 0, false, 0, nullptr, 0);
  }
  CHECK(many.count() == ShellyScanReport::MAX_ENTRIES && many.overflow() == 6, "capacity: %u / %u",
        (unsigned) many.count(), (unsigned) many.overflow());
  const std::string cut = many.format(scan_model_name, scan_configured, 120);
  CHECK(cut.size() <= 120, "cut to the limit: %u", (unsigned) cut.size());
  CHECK(cut.find("more") != std::string::npos && cut.find("\n00:") != std::string::npos, "says how many are left: %s",
        cut.c_str());
  CHECK(ShellyScanReport().format(scan_model_name, scan_configured).empty(), "an empty report is empty");

  // A second scan must not inherit the name, the model or the flags of a device of the first one (the entries are
  // reused): a Gen3 device heard with its manufacturer data only has no name and no flags.
  ShellyScanReport again;
  again.start();
  again.feed(dw, -50, true, true, 0x0002, true, 0x0010, "SBDW-002C", 9);
  again.stop();
  again.start();
  again.feed(bulb, -40, true, false, 0, false, 0, nullptr, 0);
  CHECK(again.format(scan_model_name, scan_configured) == "AA:BB:CC:00:20:03  Shelly device  -40 dBm",
        "nothing left over from the first scan: %s", again.format(scan_model_name, scan_configured).c_str());
}

static void test_trv_next_step() {
  using namespace esphome::shelly_blu_trv;
  CHECK(trv_next_step(false, false, false) == TrvNextStep::DISCONNECT, "nothing left");
  CHECK(trv_next_step(true, false, false) == TrvNextStep::SEND, "the next command uses the same connection");
  CHECK(trv_next_step(true, true, false) == TrvNextStep::SEND, "the read-back waits for the last command");
  CHECK(trv_next_step(false, true, false) == TrvNextStep::REFRESH, "then it is done");
  CHECK(trv_next_step(true, true, true) == TrvNextStep::DISCONNECT, "a failed or restarting link is not used again");
}

static void test_trv_status() {
  using namespace esphome::shelly_blu_trv;
  // The status of a TRV without errors: no errors array in the "trv" part, one in "temperature" that must be ignored.
  const std::string clean = "{\"sys\":{\"uptime\":27},\"temperature\":{\"id\":0,\"tC\":23.1,\"errors\":[\"disabled\"]},"
                            "\"trv\":{\"id\":0,\"pos\":0,\"steps\":0,\"current_C\":23.1,\"target_C\":4.0}}";
  CHECK(!parse_trv_boost(clean), "no boost object");
  CHECK(parse_trv_boost("{\"trv\":{\"current_C\":21.0,\"boost\":{\"started_at\":5,\"duration\":1800}}}"), "boost");
  CHECK(!parse_trv_boost("{\"trv\":{\"current_C\":21.0,\"boost\":null}}") && !parse_trv_boost("{}"), "boost null");
  TrvErrors e = parse_trv_errors(clean);
  CHECK(e.seen && !e.any() && e.text() == "none", "clean status: %s", e.text().c_str());

  const std::string bad = "{\"temperature\":{\"tC\":21.7},\"trv\":{\"id\":0,\"pos\":0,\"current_C\":21.7,\"override\":{\"started_at\":1,"
                          "\"duration\":200},\"errors\":[\"not_calibrated\",\"battery_low\"]}}";
  e = parse_trv_errors(bad);
  CHECK(e.seen && e.not_calibrated && e.battery_low && !e.not_mounted && !e.ext_temp_missing, "two errors");
  CHECK(e.any() && e.text() == "not_calibrated, battery_low", "text: %s", e.text().c_str());

  e = parse_trv_errors("{\"trv\":{\"current_C\":20.0,\"errors\":[\"not_mounted\",\"ext_temp_missing\"]}}");
  CHECK(e.not_mounted && e.ext_temp_missing && e.text() == "not_mounted, ext_temp_missing", "other two");

  e = parse_trv_errors("{\"sys\":{},\"temperature\":{\"errors\":[\"disabled\"]}}");
  CHECK(!e.seen && !e.any(), "no trv part: nothing known");
  e = parse_trv_errors("{\"trv\":{\"current_C\":20.0,\"errors\":[\"not_cal");
  CHECK(e.seen && !e.any(), "a cut array is ignored");

  // The object may be called "trv:0" (the id is part of the name in the Gen2 style): found by its fields.
  e = parse_trv_errors("{\"temperature:0\":{\"tC\":21.0,\"errors\":[\"disabled\"]},\"trv:0\":{\"id\":0,\"pos\":0,"
                       "\"current_C\":21.0,\"target_C\":12.0,\"errors\":[\"battery_low\"]}}");
  CHECK(e.seen && e.battery_low && !e.not_calibrated && e.text() == "battery_low", "trv:0: %s", e.text().c_str());
  e = parse_trv_errors("{\"temperature:0\":{\"tC\":21.0,\"errors\":[\"not_mounted\"]},\"trv:0\":{\"current_C\":21.0}}");
  CHECK(e.seen && !e.any(), "errors of the temperature part are not the TRV's: %s", e.text().c_str());

  CHECK(parse_trv_unixtime("{\"sys\":{\"time\":\"01:00\",\"unixtime\":5,\"offset\":3600}}") == 5, "clock not set");
  CHECK(parse_trv_unixtime("{\"sys\":{\"unixtime\":1795616700,\"offset\":3600}}") == 1795616700, "clock set");
  CHECK(parse_trv_unixtime("{\"sys\":{\"unixtime\":null}}") == -1 && parse_trv_unixtime("{}") == -1, "no clock");
  CHECK(parse_trv_unixtime("{\"unixtime\":5}") < TRV_CLOCK_SET_MIN, "5 s is below the limit");

  CHECK(trv_poll_interval_ms(false, 300000, 60000) == 300000, "no error: the normal interval");
  CHECK(trv_poll_interval_ms(true, 300000, 60000) == 60000, "an error: the short interval");
  CHECK(trv_poll_interval_ms(true, 60000, 300000) == 60000, "a short interval above the normal one does not slow down");

  CHECK(utc_offset_seconds(13 * 3600, 12 * 3600) == 3600, "winter time in Germany");
  CHECK(utc_offset_seconds(14 * 3600, 12 * 3600) == 7200, "summer time in Germany");
  CHECK(utc_offset_seconds(1 * 3600, 23 * 3600) == 7200, "across midnight, east");
  CHECK(utc_offset_seconds(23 * 3600, 1 * 3600) == -7200, "across midnight, west");
  CHECK(utc_offset_seconds(12 * 3600, 12 * 3600) == 0, "UTC");
  CHECK(utc_offset_seconds(17 * 3600 + 30 * 60, 12 * 3600) == 5 * 3600 + 30 * 60, "India, half an hour");
  CHECK(set_time_params(1795345617, 3600) == "{\"unixtime\":1795345617,\"offset\":3600}", "params: %s",
        set_time_params(1795345617, 3600).c_str());
}

struct TestCommand {
  std::string method;
  std::string params;
};

static void test_trv_queue() {
  using namespace esphome::shelly_blu_trv;
  std::deque<TestCommand> q;
  trv_queue_push(q, TestCommand{"TRV.SetTarget", "20"});
  trv_queue_push(q, TestCommand{"TRV.SetFlag", "a"});
  trv_queue_push(q, TestCommand{"TRV.SetTarget", "22"});
  CHECK(q.size() == 2 && q.back().method == "TRV.SetTarget" && q.back().params == "22", "the last target wins");

  // Different settings through one method are all kept; on, off, on ends as on.
  q.clear();
  trv_queue_push(q, TestCommand{"Trv.SetConfig", "enable"});
  trv_queue_push(q, TestCommand{"Trv.SetConfig", "min"});
  CHECK(q.size() == 2, "different params are kept");
  q.clear();
  trv_queue_push(q, TestCommand{"TRV.SetFlag", "a"});
  trv_queue_push(q, TestCommand{"TRV.ClearFlag", "a"});
  trv_queue_push(q, TestCommand{"TRV.SetFlag", "a"});
  CHECK(q.size() == 2 && q.back().method == "TRV.SetFlag", "the last switch position ends the queue");

  // Steps without a method are never merged, and the limit drops the oldest.
  q.clear();
  size_t dropped = 0;
  for (size_t i = 0; i < TRV_QUEUE_MAX + 3; i++)
    dropped += trv_queue_push(q, TestCommand{"", std::to_string(i)});
  CHECK(q.size() == TRV_QUEUE_MAX && dropped == 3 && q.front().params == "3", "limit: size=%u dropped=%u",
        (unsigned) q.size(), (unsigned) dropped);
}

// The time is taken when the command is sent, however long it waited; everything else goes out as it was queued.
static void test_trv_send_params() {
  using namespace esphome::shelly_blu_trv;
  struct Timed {
    std::string method;
    std::string params;
    std::function<std::string()> make_params;
  };
  int now = 100;
  std::deque<Timed> q;
  trv_queue_push(q, Timed{"TRV.SetTarget", "21", {}});
  trv_queue_push(q, Timed{"Sys.SetTime", "", [&now]() { return std::to_string(now); }});
  now = 200;
  trv_queue_push(q, Timed{"Sys.SetTime", "", [&now]() { return std::to_string(now); }});
  now = 700;
  CHECK(q.size() == 2, "only one waiting time command (%u)", (unsigned) q.size());
  CHECK(trv_send_params(q.front()) == "21", "fixed params");
  CHECK(trv_send_params(q.back()) == "700", "the time of sending: %s", trv_send_params(q.back()).c_str());
}

static void test_trv_status_poll() {
  using namespace esphome::shelly_blu_trv;
  CHECK(trv_status_poll_due(10, 300000, false, 0, false, 0), "first poll at once");
  CHECK(!trv_status_poll_due(100000, 300000, true, 50000, false, 0), "not before the interval");
  CHECK(trv_status_poll_due(400000, 300000, true, 50000, false, 0), "after the interval");
  CHECK(!trv_status_poll_due(1100, 300000, false, 0, true, 1000), "not right after a failure (first poll)");
  CHECK(!trv_status_poll_due(450000, 300000, true, 50000, true, 440000), "not right after a failure (later poll)");
  CHECK(trv_status_poll_due(1000 + TRV_STATUS_RETRY_MS + 1, 300000, false, 0, true, 1000), "again after the pause");
  CHECK(trv_status_poll_due(17000, 15000, false, 0, true, 1000), "a shorter interval shortens the pause");
  CHECK(!trv_status_poll_due(100, 300000, false, 0, true, 0xFFFFFFF0u), "across the millis() wrap");
}

// The TRV settings: table, write parameters, and reading the values from the config answers.
static void test_trv_settings() {
  using namespace esphome::shelly_blu_trv;
  for (uint8_t i = 0; i < SETTING_COUNT; i++) {
    CHECK(find_setting(SETTINGS[i].conf) == i, "setting %u is found by its key", (unsigned) i);
    CHECK(SETTINGS[i].scale > 0, "scale of %s", SETTINGS[i].conf);
  }
  CHECK(find_setting("nope") == 0xFF, "unknown key");
  const auto def = [](const char *conf) -> const SettingDef & { return SETTINGS[find_setting(conf)]; };

  // Writing: the method and the parameters, in the shape of the documentation.
  CHECK(std::string(setting_write_method(def("max_target_temperature"))) == "Trv.SetConfig", "method trv");
  CHECK(std::string(setting_write_method(def("temperature_offset"))) == "Temperature.SetConfig", "method temp");
  CHECK(std::string(setting_write_method(def("child_lock"))) == "Sys.SetConfig", "method sys");
  CHECK(setting_params(def("max_target_temperature"), 25.5, "") == "{\"id\":0,\"config\":{\"max_target_C\":25.5}}", "max");
  CHECK(setting_params(def("default_boost_duration"), 30, "") == "{\"id\":0,\"config\":{\"default_boost_duration\":1800}}",
        "boost minutes become seconds");
  CHECK(setting_params(def("temperature_offset"), -1.5, "") == "{\"id\":0,\"config\":{\"offset_C\":-1.5}}", "offset");
  CHECK(setting_params(def("display_brightness"), 4, "") == "{\"id\":0,\"config\":{\"ui\":{\"brightness\":4}}}", "brightness");
  CHECK(setting_params(def("child_lock"), 1, "") == "{\"id\":0,\"config\":{\"ui\":{\"lock\":true}}}", "lock on");
  CHECK(setting_params(def("silent_mode"), 0, "") == "{\"id\":0,\"config\":{\"flags\":{\"silent_mode\":false}}}", "flag off");
  CHECK(setting_params(def("override_enable"), 1, "") == "{\"id\":0,\"config\":{\"override_enable\":true}}", "override");
  CHECK(setting_params(def("temperature_units"), 0, "F") == "{\"id\":0,\"config\":{\"ui\":{\"t_units\":\"F\"}}}", "units");
  CHECK(setting_params(def("device_name"), 0, "Bad\"room") == "{\"id\":0,\"config\":{\"device\":{\"name\":\"Bad\\\"room\"}}}",
        "name is escaped");

  // Reading.
  const std::string trv = "{\"id\":0,\"enable\":true,\"override_enable\":false,\"min_valve_position\":0,"
                          "\"default_boost_duration\":1800,\"default_override_duration\":2147483647,"
                          "\"default_override_target_C\":8,\"max_compensation_C\":3.5,\"min_target_C\":5.0,"
                          "\"max_target_C\":30.0,\"flags\":[\"anticlog\",\"silent_mode\"]}";
  SettingValue v = parse_setting(def("default_boost_duration"), trv);
  CHECK(v.found && v.value == 30, "boost 1800 s = 30 min");
  v = parse_setting(def("default_override_duration"), trv);
  CHECK(!v.found, "no-limit is not shown as a number");
  v = parse_setting(def("max_compensation"), trv);
  CHECK(v.found && v.value == 3.5, "compensation");
  v = parse_setting(def("default_override_temperature"), trv);
  CHECK(v.found && v.value == 8, "override target");
  v = parse_setting(def("override_enable"), trv);
  CHECK(v.found && v.value == 0, "override_enable false (not confused with enable)");
  v = parse_setting(def("silent_mode"), trv);
  CHECK(v.found && v.value == 1, "flag set");
  v = parse_setting(def("floor_heating"), trv);
  CHECK(v.found && v.value == 0, "flag not in the list is off");
  v = parse_setting(def("silent_mode"), "{\"id\":0,\"enable\":true}");
  CHECK(!v.found, "no flags list: unknown");
  v = parse_setting(def("silent_mode"), "{\"flags\":[]}");
  CHECK(v.found && v.value == 0, "empty flags list: off");
  const std::string sys = "{\"device\":{\"name\":\"Valve\",\"mac\":\"AA\"},\"ui\":{\"lock\":true,\"flip\":false,"
                          "\"brightness\":5,\"t_units\":\"C\"},\"ble\":{\"interval_ms\":100}}";
  v = parse_setting(def("device_name"), sys);
  CHECK(v.found && v.text == "Valve", "name");
  v = parse_setting(def("child_lock"), sys);
  CHECK(v.found && v.value == 1, "lock");
  v = parse_setting(def("display_flip"), sys);
  CHECK(v.found && v.value == 0, "flip");
  v = parse_setting(def("display_brightness"), sys);
  CHECK(v.found && v.value == 5, "brightness");
  v = parse_setting(def("temperature_units"), sys);
  CHECK(v.found && v.text == "C", "units");
  v = parse_setting(def("device_name"), "{\"ui\":{\"lock\":true}}");
  CHECK(!v.found, "no device part: unknown");
  v = parse_setting(def("temperature_offset"), "{\"id\":0,\"offset_C\":-0.5}");
  CHECK(v.found && v.value == -0.5, "offset");
}

int main() {
  test_uuids();
  test_base64url();
  test_rpc_frame();
  test_rpc_response_ok();
  test_rpc_log_text();
  test_state_cache();
  test_text_helpers();
  test_scan_report();
  test_trv_next_step();
  test_trv_status();
  test_trv_queue();
  test_trv_send_params();
  test_trv_status_poll();
  test_trv_settings();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
