#pragma once

// The TRV's settings that can be written from YAML entities (numbers, switches, a select, a text). Pure helpers, no
// ESPHome and no NimBLE, so the host tests cover them. Names and ranges are from the Shelly BLU TRV documentation
// (Trv.SetConfig, Temperature.SetConfig, Sys.SetConfig).

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace esphome::shelly_blu_trv {

enum class SettingKind : uint8_t { NUMBER, SWITCH, SELECT, TEXT };

// Where a setting lives: which RPC method writes it and which one reads it.
//   TRV          Trv.SetConfig {"config":{"<key>":v}}                 Trv.GetConfig
//   FLAG         Trv.SetConfig {"config":{"flags":{"<key>":bool}}}    Trv.GetConfig ("flags":["<key>",...])
//   TEMPERATURE  Temperature.SetConfig {"config":{"<key>":v}}         Temperature.GetConfig
//   UI           Sys.SetConfig {"config":{"ui":{"<key>":v}}}          Sys.GetConfig
//   DEVICE       Sys.SetConfig {"config":{"device":{"<key>":v}}}      Sys.GetConfig
enum class SettingPart : uint8_t { TRV, FLAG, TEMPERATURE, UI, DEVICE };

struct SettingDef {
  const char *conf;  // the YAML key
  const char *key;   // the field name in the TRV's config (for a flag: the flag's name)
  SettingKind kind;
  SettingPart part;
  double scale;  // the TRV's value divided by this is what Home Assistant shows (60: the TRV counts seconds)
  int decimals;  // digits written for a number
};

// The index of a setting is its place in this table. The entities look theirs up by the YAML key.
inline constexpr SettingDef SETTINGS[] = {
    {"min_target_temperature", "min_target_C", SettingKind::NUMBER, SettingPart::TRV, 1, 1},
    {"max_target_temperature", "max_target_C", SettingKind::NUMBER, SettingPart::TRV, 1, 1},
    {"default_override_temperature", "default_override_target_C", SettingKind::NUMBER, SettingPart::TRV, 1, 1},
    {"default_override_duration", "default_override_duration", SettingKind::NUMBER, SettingPart::TRV, 60, 0},
    {"default_boost_duration", "default_boost_duration", SettingKind::NUMBER, SettingPart::TRV, 60, 0},
    {"max_compensation", "max_compensation_C", SettingKind::NUMBER, SettingPart::TRV, 1, 1},
    {"min_valve_position", "min_valve_position", SettingKind::NUMBER, SettingPart::TRV, 1, 0},
    {"temperature_offset", "offset_C", SettingKind::NUMBER, SettingPart::TEMPERATURE, 1, 1},
    {"display_brightness", "brightness", SettingKind::NUMBER, SettingPart::UI, 1, 0},
    {"override_enable", "override_enable", SettingKind::SWITCH, SettingPart::TRV, 1, 0},
    {"child_lock", "lock", SettingKind::SWITCH, SettingPart::UI, 1, 0},
    {"display_flip", "flip", SettingKind::SWITCH, SettingPart::UI, 1, 0},
    {"floor_heating", "floor_heating", SettingKind::SWITCH, SettingPart::FLAG, 1, 0},
    {"accel", "accel", SettingKind::SWITCH, SettingPart::FLAG, 1, 0},
    {"auto_calibrate", "auto_calibrate", SettingKind::SWITCH, SettingPart::FLAG, 1, 0},
    {"anticlog", "anticlog", SettingKind::SWITCH, SettingPart::FLAG, 1, 0},
    {"power_save", "power_save", SettingKind::SWITCH, SettingPart::FLAG, 1, 0},
    {"silent_mode", "silent_mode", SettingKind::SWITCH, SettingPart::FLAG, 1, 0},
    {"temperature_units", "t_units", SettingKind::SELECT, SettingPart::UI, 1, 0},
    {"device_name", "name", SettingKind::TEXT, SettingPart::DEVICE, 1, 0},
};
inline constexpr uint8_t SETTING_COUNT = sizeof(SETTINGS) / sizeof(SETTINGS[0]);

// The table index of a YAML key, 0xFF when there is none.
inline uint8_t find_setting(const char *conf) {
  for (uint8_t i = 0; i < SETTING_COUNT; i++)
    if (std::strcmp(SETTINGS[i].conf, conf) == 0)
      return i;
  return 0xFF;
}

// The method that reads the part of the config a setting lives in (0 Trv, 1 Temperature, 2 Sys), and the one that
// writes it.
inline int setting_read_step(const SettingDef &d) {
  switch (d.part) {
    case SettingPart::TRV:
    case SettingPart::FLAG:
      return 0;
    case SettingPart::TEMPERATURE:
      return 1;
    default:
      return 2;
  }
}
inline const char *setting_read_method(int step) {
  static const char *const METHODS[3] = {"Trv.GetConfig", "Temperature.GetConfig", "Sys.GetConfig"};
  return METHODS[step];
}
inline const char *setting_write_method(const SettingDef &d) {
  switch (setting_read_step(d)) {
    case 0:
      return "Trv.SetConfig";
    case 1:
      return "Temperature.SetConfig";
    default:
      return "Sys.SetConfig";
  }
}

inline std::string setting_json_escape(const std::string &s) {
  std::string out;
  for (const char c : s) {
    if (c == '"' || c == '\\')
      out += '\\';
    if (static_cast<unsigned char>(c) >= 0x20)
      out += c;
  }
  return out;
}

// The parameters of the write: for a number or a switch `value` (a switch: non-zero is on), for a select or a text
// `text`. The number is given as Home Assistant shows it and is converted back (minutes to seconds).
inline std::string setting_params(const SettingDef &d, double value, const std::string &text) {
  std::string v;
  char buf[32];
  switch (d.kind) {
    case SettingKind::NUMBER:
      std::snprintf(buf, sizeof(buf), "%.*f", d.decimals, value * d.scale);
      v = buf;
      break;
    case SettingKind::SWITCH:
      v = value != 0 ? "true" : "false";
      break;
    default:
      v = "\"" + setting_json_escape(text) + "\"";
      break;
  }
  const std::string field = "\"" + std::string(d.key) + "\":" + v;
  std::string config;
  switch (d.part) {
    case SettingPart::FLAG:
      config = "\"flags\":{" + field + "}";
      break;
    case SettingPart::UI:
      config = "\"ui\":{" + field + "}";
      break;
    case SettingPart::DEVICE:
      config = "\"device\":{" + field + "}";
      break;
    default:
      config = field;
      break;
  }
  return "{\"id\":0,\"config\":{" + config + "}}";
}

// What a config answer says about one setting.
struct SettingValue {
  bool found{false};
  double value{0};  // a number as Home Assistant shows it; a switch: 1 or 0
  std::string text;
};

// The TRV answers "no limit" for the default override duration with the largest 32-bit number; that is not a number of
// minutes to show.
inline constexpr double TRV_NO_LIMIT = 2147483647.0;

// Reads one setting from the answer of Trv.GetConfig, Temperature.GetConfig or Sys.GetConfig (or any JSON that
// contains such a config). A setting that is not in the answer is "not found", never zero.
inline SettingValue parse_setting(const SettingDef &d, const std::string &json) {
  SettingValue r;
  size_t from = 0;
  if (d.part == SettingPart::UI || d.part == SettingPart::DEVICE) {
    // "name", "lock" ... are common words: only look inside "ui" / "device".
    from = json.find(d.part == SettingPart::UI ? "\"ui\":" : "\"device\":");
    if (from == std::string::npos)
      return r;
  }
  if (d.part == SettingPart::FLAG) {
    // Active flags only: "flags":["silent_mode","anticlog"]. No list at all means the answer says nothing about flags.
    const size_t list = json.find("\"flags\":[");
    if (list == std::string::npos)
      return r;
    const size_t end = json.find(']', list);
    if (end == std::string::npos)
      return r;
    r.found = true;
    r.value = json.substr(list, end - list).find("\"" + std::string(d.key) + "\"") != std::string::npos ? 1 : 0;
    return r;
  }
  const std::string key = "\"" + std::string(d.key) + "\":";
  const size_t at = json.find(key, from);
  if (at == std::string::npos)
    return r;
  const char *p = json.c_str() + at + key.size();
  while (*p == ' ')
    p++;
  switch (d.kind) {
    case SettingKind::NUMBER: {
      if (*p != '-' && (*p < '0' || *p > '9'))
        return r;
      const double raw = std::strtod(p, nullptr);
      if (raw >= TRV_NO_LIMIT)
        return r;
      r.found = true;
      r.value = raw / d.scale;
      break;
    }
    case SettingKind::SWITCH:
      if (std::strncmp(p, "true", 4) == 0) {
        r.found = true;
        r.value = 1;
      } else if (std::strncmp(p, "false", 5) == 0) {
        r.found = true;
        r.value = 0;
      }
      break;
    default: {
      if (*p != '"')
        return r;
      p++;
      std::string s;
      while (*p != '\0' && *p != '"') {
        if (*p == '\\' && p[1] != '\0')
          p++;
        s += *p++;
      }
      if (*p != '"')
        return r;
      r.found = true;
      r.text = s;
      break;
    }
  }
  return r;
}

}  // namespace esphome::shelly_blu_trv
