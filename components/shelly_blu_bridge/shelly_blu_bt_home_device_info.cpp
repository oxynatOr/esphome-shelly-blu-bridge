#include "shelly_blu_bt_home_device.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

// The read chain itself is the DeviceInfoTask (shelly_blu_info_tasks.h).

void ShellyBluBtHomeDevice::trigger_device_info_read() {
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  if (!ensure_device_info_().has_firmware_sensor()) {
    ESP_LOGI(TAG, "Firmware sensor not configured - values will be logged only");
  }

  ESP_LOGD(TAG, "config: device_info requested");
  if (!this->start_task_(device_info_task_, ButtonConfigPhase::READ_DEVICE_INFO)) {
    ESP_LOGW(TAG, "config: device_info: busy reason=other_operation_in_progress");
    return;
  }
  request_config_press_("this wakes the device so it can be read");

  ensure_device_info_().begin_session();

  this->set_timeout("read_device_info_button_press_timeout", config_press_timeout_ms_(), [this]() {
    if (!waiting_for_button_press_ || config_phase_ != ButtonConfigPhase::READ_DEVICE_INFO)
      return;
    abort_config_("no button press arrived in time",
                  "press the device button while the bridge asks for it");
  });
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
