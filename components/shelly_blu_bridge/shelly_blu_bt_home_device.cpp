#include "shelly_blu_bt_home_device.h"
#include "shelly_blu_bridge.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

// The device info task knows the multiclick and buzzer tasks of a model that has them (the Button
// calls set_multiclick/set_buzzer when it creates them).
DeviceInfoTask &ShellyBluBtHomeDevice::ensure_device_info_() {
  if (device_info_task_ == nullptr) {
    device_info_task_ = new DeviceInfoTask(nullptr, nullptr, &beacon_task_);  // NOLINT(cppcoreguidelines-owning-memory)
    device_info_task_->set_skip_identity_read(!this->device_info_reads_identity_());
  }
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

}  // namespace shelly_blu_bridge
}  // namespace esphome
