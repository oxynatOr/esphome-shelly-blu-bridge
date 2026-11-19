#pragma once

#include <cstdint>

struct ble_gatt_error;
struct ble_gatt_attr;

namespace esphome::shelly_blu_bridge {

// Defined in rpc_channel.cpp (the RPC channel reads the data characteristic with it).
int gattc_read_data_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                       struct ble_gatt_attr *attr, void *arg);

}  // namespace esphome::shelly_blu_bridge
