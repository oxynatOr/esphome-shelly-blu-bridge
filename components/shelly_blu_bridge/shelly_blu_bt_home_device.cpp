#include "shelly_blu_bt_home_device.h"
#include "shelly_blu_bridge.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

// The device info task knows the multiclick and buzzer tasks of a model that has them (the Button
// calls set_multiclick/set_buzzer when it creates them).
DeviceInfoTask &ShellyBluBtHomeDevice::ensure_device_info_() {
  if (device_info_task_ == nullptr)
    device_info_task_ = new DeviceInfoTask(nullptr, nullptr, &beacon_task_);  // NOLINT(cppcoreguidelines-owning-memory)
  return *device_info_task_;
}

// A connection that no task asked for: read the firmware version once, when a sensor wants it.
void ShellyBluBtHomeDevice::on_idle_connected_() {
  if (device_info_task_ != nullptr && device_info_task_->has_firmware_sensor() && !device_info_task_->firmware_read()) {
    ESP_LOGD("shelly_blu_btn", "device_info: auto_read_firmware start");
    device_info_task_->auto_read_firmware(*this);
  }
}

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
