#pragma once

// Small pure helpers of the TRV component (no ESPHome, no NimBLE), so the host tests cover them.

#include <cstdint>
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

inline TrvErrors parse_trv_errors(const std::string &status_json) {
  TrvErrors e;
  const size_t trv = status_json.find("\"trv\":{");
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

}  // namespace esphome::shelly_blu_trv
