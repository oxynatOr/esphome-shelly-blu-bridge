#pragma once

// The NVS record of a device. Its layout is a contract with nodes already in the field: a change of size
// or order makes them lose their settings, so a host test pins it.

#include <cstdint>

namespace esphome {
namespace shelly_blu_bridge {

// v2 added remembered_passkey; load_state_cache_() drops any other version, so a device coming from v1 simply
// re-reads its settings on the next device-info read.
inline constexpr uint32_t BUTTON_STATE_CACHE_MAGIC = 0x53424231UL;
inline constexpr uint8_t BUTTON_STATE_CACHE_VERSION = 2;
inline constexpr uint8_t CACHE_FLAG_BUZZER_ENABLED = 0x01;
inline constexpr uint8_t CACHE_FLAG_BEACON_ENABLED = 0x02;

struct ButtonStateCache {
  uint32_t magic;
  uint8_t version;
  uint8_t multiclick_speed;
  uint8_t flags;
  uint8_t max_clicks;
  uint8_t status_byte;
  uint8_t reserved[2];
  // The passkey provisioning last wrote, which is the PIN the device expects from then on.
  // Without this the user has to copy it into ble_passkey by hand or the next bond fails.
  uint32_t remembered_passkey;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
