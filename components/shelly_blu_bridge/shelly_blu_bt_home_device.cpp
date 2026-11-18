#include "shelly_blu_bt_home_device.h"
#include "shelly_blu_bridge.h"

namespace esphome {
namespace shelly_blu_bridge {

// bridge_ is set by ShellyBluBridge::register_device(), before any task can run.
ShellyBluLink &ShellyBluBtHomeDevice::link() { return *this->bridge_; }

const uint8_t ShellyBluBtHomeDevice::UUID_BEACON_MODE_LE[16] = {
  0x7e, 0x95, 0x9e, 0xcb,
  0x2d, 0x95,
  0x61, 0x47,
  0xa7, 0xe1,
  0x44, 0x16, 0x49, 0x4a, 0x5b, 0xfa
};
// d56a3410-115e-41d1-945b-3a7f189966a1 (little-endian). The bytes used to be in GUID order (first three
// groups swapped, rest not), which NimBLE never matches; nothing used the constant until the H&T info read.
const uint8_t ShellyBluBtHomeDevice::UUID_DEVICE_TIME_LE[16] = {
  0xa1, 0x66, 0x99, 0x18, 0x7f, 0x3a, 0x5b, 0x94,
  0xd1, 0x41, 0x5e, 0x11, 0x10, 0x34, 0x6a, 0xd5
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
