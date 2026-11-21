#include "shelly_blu_button.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

// The buzzer and beacon writes themselves are SwitchSettingTasks (shelly_blu_switch_tasks.h).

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

void ShellyBluButton::trigger_time_sync() {
  if (time_sync_task_ == nullptr || !time_sync_task_->time_component()) {
    ESP_LOGW(TAG, "announce: time_sync: failed reason=time_component_missing");
    ESP_LOGW(TAG, "hint: set time_id in shelly_blu_button1 YAML config");
    return;
  }

  auto now = time_sync_task_->time_component()->now();
  if (!now.is_valid()) {
    ESP_LOGW(TAG, "announce: time_sync: failed reason=time_not_synced");
    ESP_LOGW(TAG, "hint: wait for SNTP sync and retry");
    return;
  }

  // No press gate here, and there never was one: SYNC_TIME connects straight away. The
  // "press the button" banner this used to print was simply wrong — nothing waited for
  // the press, and nothing would have timed out if it never came.
  ESP_LOGI(TAG, "config: time_sync requested timestamp=%u", (unsigned) now.timestamp);

  this->start_task_(time_sync_task_, ButtonConfigPhase::SYNC_TIME);
  announce_notice_("SYNCING THE CLOCK", "the bridge connects to the device now, this can take a few seconds",
                   "the device clock is set to the current time");
  publish_prov_status_("Syncing time");
  this->bridge_->request_connection(this);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
