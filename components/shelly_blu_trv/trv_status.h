#pragma once

// Small pure helpers of the TRV component (no ESPHome, no NimBLE), so the host tests cover them.

#include <cstdint>
#include <cstdlib>
#include <string>

namespace esphome::shelly_blu_trv {

// The errors the TRV reports in the "trv" part of Shelly.GetStatus: "errors":["not_calibrated","battery_low",...].
// The array is missing when there is no error. The "temperature" part has an errors array of its own, which is not
// what this is about.
struct TrvErrors {
  bool seen{false};  // the status had a "trv" part; without it nothing is known
  bool not_calibrated{false};
  bool not_mounted{false};  // the back cover is open
  bool battery_low{false};
  bool ext_temp_missing{false};  // an external temperature is enabled but has not arrived for a long time

  bool any() const { return this->not_calibrated || this->not_mounted || this->battery_low || this->ext_temp_missing; }

  // "none", or the names separated by ", ".
  std::string text() const {
    std::string out;
    const auto add = [&out](bool on, const char *name) {
      if (!on)
        return;
      if (!out.empty())
        out += ", ";
      out += name;
    };
    add(this->not_calibrated, "not_calibrated");
    add(this->not_mounted, "not_mounted");
    add(this->battery_low, "battery_low");
    add(this->ext_temp_missing, "ext_temp_missing");
    return out.empty() ? "none" : out;
  }
};

// The "trv" part is found by its own field "current_C" and not by the name of the object: the documentation shows
// "trv", a Gen2-style firmware may name it "trv:0". The errors of the "temperature" part come before it and are not
// looked at.
inline TrvErrors parse_trv_errors(const std::string &status_json) {
  TrvErrors e;
  const size_t trv = status_json.find("\"current_C\":");
  if (trv == std::string::npos)
    return e;
  e.seen = true;
  const size_t key = status_json.find("\"errors\":[", trv);
  if (key == std::string::npos)
    return e;
  const size_t start = key + 10;
  const size_t end = status_json.find(']', start);
  if (end == std::string::npos)
    return e;
  const std::string list = status_json.substr(start, end - start);
  const auto has = [&list](const char *name) { return list.find(std::string("\"") + name + "\"") != std::string::npos; };
  e.not_calibrated = has("not_calibrated");
  e.not_mounted = has("not_mounted");
  e.battery_low = has("battery_low");
  e.ext_temp_missing = has("ext_temp_missing");
  return e;
}

// Whether a boost is running: the "trv" part has a "boost" object then ("boost":{"started_at":..,"duration":..}) and
// none (or null) otherwise. false as well when the status has no "trv" part.
inline bool parse_trv_boost(const std::string &status_json) {
  const size_t trv = status_json.find("\"current_C\":");
  if (trv == std::string::npos)
    return false;
  const size_t key = status_json.find("\"boost\":{", trv);
  return key != std::string::npos;
}

// How long to wait before the next status poll: the normal interval, or the shorter one while the TRV reports an
// error (it is only in the status, not in the BTHome packets). A "shorter" interval that is longer than the normal one
// does not make the polling slower.
inline uint32_t trv_poll_interval_ms(bool error_active, uint32_t normal_ms, uint32_t error_ms) {
  return (error_active && error_ms < normal_ms) ? error_ms : normal_ms;
}

// The clock of the TRV from its status ("sys":{"time":"01:00","unixtime":5,...}), -1 when the status has none. A TRV
// that restarted counts from 1970, so a value below this is "not set".
inline constexpr long TRV_CLOCK_SET_MIN = 1000000000L;
inline long parse_trv_unixtime(const std::string &status_json) {
  const size_t key = status_json.find("\"unixtime\":");
  if (key == std::string::npos)
    return -1;
  const char *p = status_json.c_str() + key + 11;
  if (*p < '0' || *p > '9')
    return -1;
  return std::strtol(p, nullptr, 10);
}

// Offset of the local time from UTC in seconds, from the seconds since midnight of the same moment in both. The
// result is within -12 h .. +14 h (the range of the time zones), a multiple of 60.
inline int utc_offset_seconds(int local_seconds_of_day, int utc_seconds_of_day) {
  int d = local_seconds_of_day - utc_seconds_of_day;
  if (d > 14 * 3600)
    d -= 86400;
  else if (d <= -12 * 3600)
    d += 86400;
  return (d / 60) * 60;
}

// The parameters of Sys.SetTime: the time in UTC and the offset of the local time (a multiple of 60 s).
inline std::string set_time_params(uint32_t unixtime, int offset_s) {
  return "{\"unixtime\":" + std::to_string(unixtime) + ",\"offset\":" + std::to_string(offset_s) + "}";
}

// What to do with the open connection once an operation is over.
enum class TrvNextStep { SEND, REFRESH, DISCONNECT };

// link_done: the connection is not to be used any more, whatever is waiting.
inline TrvNextStep trv_next_step(bool commands_waiting, bool refresh_due, bool link_done) {
  if (link_done)
    return TrvNextStep::DISCONNECT;
  if (commands_waiting)
    return TrvNextStep::SEND;
  return refresh_due ? TrvNextStep::REFRESH : TrvNextStep::DISCONNECT;
}

}  // namespace esphome::shelly_blu_trv
