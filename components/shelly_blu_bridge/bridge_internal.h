#pragma once

#include <cstdint>

struct ble_gatt_error;
struct ble_gatt_attr;

namespace esphome::shelly_blu_bridge {

// Defined in bridge_rpc.cpp, started from ShellyBluBridge::loop() in shelly_blu_bridge.cpp.
int gattc_read_data_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                       struct ble_gatt_attr *attr, void *arg);

}  // namespace esphome::shelly_blu_bridge
