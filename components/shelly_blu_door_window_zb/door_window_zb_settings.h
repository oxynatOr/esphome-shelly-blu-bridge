#pragma once

// The settings the Door/Window Outdoor ZB (SBDW-302C) and Mini ZB (SBDW-203C) store themselves, one GATT characteristic
// each. Sizes and byte order come from captures of the official app (this model and the Motion ZB, which has the same
// light thresholds), meanings and the range from Shelly's API page of the SBDW-103C, the only one there is. Pure data and helpers, no ESPHome and no NimBLE, so the host tests cover them.

#include <cstdint>
#include <cstring>

namespace esphome {
namespace shelly_blu_door_window_zb {

struct SettingDef {
  const char *conf;      // the YAML key
  uint8_t uuid_le[16];   // NimBLE byte order: the full reversal of the text form
  uint8_t size;          // bytes on the wire, little endian
  uint16_t max;          // largest value the bridge writes
  bool needs_light;      // only on the models with a light sensor
};

// The index of a setting is its place in this table. The entities look theirs up by the YAML key.
inline constexpr SettingDef SETTINGS[] = {
  // 86e7cc43-19f4-4f38-b5ad-1ae586237e2a: smallest tilt that is reported, in degrees, default 1
  {"angle_threshold",
   {0x2a, 0x7e, 0x23, 0x86, 0xe5, 0x1a, 0xad, 0xb5, 0x38, 0x4f, 0xf4, 0x19, 0x43, 0xcc, 0xe7, 0x86}, 2, 90, false},
  // 68348d04-f62c-435d-b075-cc54b9f049cc: 0 off (default), 1 on
  {"zigbee_switch",
   {0xcc, 0x49, 0xf0, 0xb9, 0x54, 0xcc, 0x75, 0xb0, 0x5d, 0x43, 0x2c, 0xf6, 0x04, 0x8d, 0x34, 0x68}, 1, 1, false},
  // c1a32099-32e8-42d8-99bb-b90ce4abe841: about lux, default 50
  {"dark_threshold",
   {0x41, 0xe8, 0xab, 0xe4, 0x0c, 0xb9, 0xbb, 0x99, 0xd8, 0x42, 0xe8, 0x32, 0x99, 0x20, 0xa3, 0xc1}, 2, 0xFFFF, true},
  // c1a32099-32e8-42d8-99bb-b90ce4abe842: about lux, default 500
  {"bright_threshold",
   {0x42, 0xe8, 0xab, 0xe4, 0x0c, 0xb9, 0xbb, 0x99, 0xd8, 0x42, 0xe8, 0x32, 0x99, 0x20, 0xa3, 0xc1}, 2, 0xFFFF, true},
};
inline constexpr uint8_t SETTING_COUNT = sizeof(SETTINGS) / sizeof(SETTINGS[0]);
inline constexpr uint8_t SETTING_NONE = 0xFF;

inline uint8_t find_setting(const char *conf) {
  for (uint8_t i = 0; i < SETTING_COUNT; i++) {
    if (std::strcmp(SETTINGS[i].conf, conf) == 0)
      return i;
  }
  return SETTING_NONE;
}

// Writes the value to out[2] in the size the characteristic has. Returns the number of bytes.
inline uint8_t encode_setting(const SettingDef &def, uint16_t value, uint8_t out[2]) {
  out[0] = (uint8_t) (value & 0xFF);
  out[1] = (uint8_t) (value >> 8);
  return def.size;
}

// False when the device did not return exactly the bytes the setting has.
inline bool decode_setting(const SettingDef &def, const uint8_t *data, uint16_t len, uint16_t &value) {
  if (data == nullptr || len != def.size)
    return false;
  value = def.size == 1 ? data[0] : (uint16_t) (data[0] | (data[1] << 8));
  return true;
}

// BTHome 0x64 as text. nullptr for a level the documentation does not name.
inline const char *light_level_to_str(uint8_t level) {
  switch (level) {
    case 0:  return "dark";
    case 1:  return "twilight";
    case 2:  return "bright";
    default: return nullptr;
  }
}

}  // namespace shelly_blu_door_window_zb
}  // namespace esphome
