#include "shelly_blu_button.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

// The buzzer and beacon writes themselves are SwitchSettingTasks (shelly_blu_handle_tasks.h).

void ShellyBluButton::set_buzzer_enabled(bool enabled) {
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  ensure_buzzer_().request(enabled);

  ESP_LOGD(TAG, "config: buzzer requested target=%s", enabled ? "on" : "off");
  this->start_task_(buzzer_task_, ButtonConfigPhase::BUZZER);
  request_config_press_("this confirms the buzzer change");
}

void ShellyBluBtHomeDevice::set_beacon_enabled(bool enabled) {
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  beacon_task_.request(enabled);

  ESP_LOGD(TAG, "config: beacon requested target=%s", enabled ? "on" : "off");
  this->start_task_(&beacon_task_, ButtonConfigPhase::BEACON);
  request_config_press_("this confirms the beacon change");
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
