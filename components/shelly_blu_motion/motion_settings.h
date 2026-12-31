#pragma once

// The settings the Motion ZB stores itself, one GATT characteristic each (names, defaults and meanings from the Shelly
// BLU API documentation, sizes and byte order checked against a capture of the official app). Pure data and helpers, no
// ESPHome and no NimBLE, so the host tests cover them.

#include <cstdint>
#include <cstring>

namespace esphome {
namespace shelly_blu_motion {

struct SettingDef {
  const char *conf;      // the YAML key
  uint8_t uuid_le[16];   // NimBLE byte order: the full reversal of the text form
  uint8_t size;          // bytes on the wire, little endian
  uint16_t max;          // largest value the bridge writes
};

// The index of a setting is its place in this table. The entities look theirs up by the YAML key.
inline constexpr SettingDef SETTINGS[] = {
  // 219a1ecc-2567-4378-9dbd-0c97d10630ad: seconds without motion until "clear", default 60
  {"hold_time",
   {0xad, 0x30, 0x06, 0xd1, 0x97, 0x0c, 0xbd, 0x9d, 0x78, 0x43, 0x67, 0x25, 0xcc, 0x1e, 0x9a, 0x21}, 2, 0xFFFF},
  // 21b5b57b-da8d-4ea4-baf8-7654a2214650: 0 low, 1 medium (default), 2 high
  {"motion_sensitivity",
   {0x50, 0x46, 0x21, 0xa2, 0x54, 0x76, 0xf8, 0xba, 0xa4, 0x4e, 0x8d, 0xda, 0x7b, 0xb5, 0xb5, 0x21}, 1, 2},
  // 24f52308-6cc6-4065-acf0-1d4574d9ba0f: 0 off, 1 low (default), 2 high
  {"led_level",
   {0x0f, 0xba, 0xd9, 0x74, 0x45, 0x1d, 0xf0, 0xac, 0x65, 0x40, 0xc6, 0x6c, 0x08, 0x23, 0xf5, 0x24}, 1, 2},
  // c1a32099-32e8-42d8-99bb-b90ce4abe841: about lux, default 50
  {"dark_threshold",
   {0x41, 0xe8, 0xab, 0xe4, 0x0c, 0xb9, 0xbb, 0x99, 0xd8, 0x42, 0xe8, 0x32, 0x99, 0x20, 0xa3, 0xc1}, 2, 0xFFFF},
  // c1a32099-32e8-42d8-99bb-b90ce4abe842: about lux, default 500
  {"bright_threshold",
   {0x42, 0xe8, 0xab, 0xe4, 0x0c, 0xb9, 0xbb, 0x99, 0xd8, 0x42, 0xe8, 0x32, 0x99, 0x20, 0xa3, 0xc1}, 2, 0xFFFF},
  // 68348d04-f62c-435d-b075-cc54b9f049cc: 0 off (default), 1 on
  {"zigbee_switch",
   {0xcc, 0x49, 0xf0, 0xb9, 0x54, 0xcc, 0x75, 0xb0, 0x5d, 0x43, 0x2c, 0xf6, 0x04, 0x8d, 0x34, 0x68}, 1, 1},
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

}  // namespace shelly_blu_motion
}  // namespace esphome
