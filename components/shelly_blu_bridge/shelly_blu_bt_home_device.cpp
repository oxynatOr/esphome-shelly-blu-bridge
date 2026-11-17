#include "shelly_blu_bt_home_device.h"
#include "shelly_blu_bridge.h"

namespace esphome {
namespace shelly_blu_bridge {

// bridge_ is set by ShellyBluBridge::register_device(), before any task can run.
ShellyBluLink &ShellyBluBtHomeDevice::link() { return *this->bridge_; }

}  // namespace shelly_blu_bridge
}  // namespace esphome
