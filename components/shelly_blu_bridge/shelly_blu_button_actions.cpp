#include "shelly_blu_button.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

#include "host/ble_gatt.h"
#include "host/ble_hs.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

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

bool ShellyBluBtHomeDevice::start_task_(ShellyBluTask *task, ButtonConfigPhase phase) {
  if (!runner_.start(task))
    return false;
  config_phase_ = phase;
  return true;
}

void ShellyBluBtHomeDevice::task_done(ShellyBluTask *task, bool ok) {
  runner_.finish(task);
  config_phase_ = ButtonConfigPhase::NONE;
  publish_prov_status_("Idle");
}

void ShellyBluBtHomeDevice::task_settings_changed() { save_state_cache_(); }

void ShellyBluBtHomeDevice::task_finish(ShellyBluTask *task, const char *result) {
  runner_.finish(task);
  finish_config_(result);
}

void ShellyBluBtHomeDevice::trigger_locate() {
  if (!beacon_task_.enabled()) {
    ESP_LOGW(TAG, "announce: locate: failed reason=beacon_disabled");
    ESP_LOGW(TAG, "hint: enable beacon mode and confirm with button press");
    return;
  }

  ESP_LOGI(TAG, "announce: locate: requested");
  ESP_LOGI(TAG, "announce: locate: start beacon_enabled=true");

  // Before, a locate request overwrote the phase of whatever was running; a task in progress is now left alone.
  if (!this->start_task_(&locate_task_, ButtonConfigPhase::LOCATE)) {
    ESP_LOGW(TAG, "announce: locate: busy reason=other_operation_in_progress");
    return;
  }
  announce_notice_("LOCATING THE DEVICE", "the bridge connects now, this can take a few seconds",
                   "the device then beeps and blinks for about 30 seconds");
  publish_prov_status_("Locating");
  this->bridge_->request_connection(this);
}

// ==================== Factory Reset ====================

void ShellyBluBtHomeDevice::task_fail(ShellyBluTask *task, const char *reason, const char *hint) {
  runner_.finish(task);
  abort_config_(reason, hint);
}

void ShellyBluBtHomeDevice::trigger_factory_reset() {
  if (config_phase_ != ButtonConfigPhase::NONE || prov_task_.active()) {
    ESP_LOGW(TAG, "announce: factory_reset: busy reason=other_operation_in_progress");
    return;
  }
  ESP_LOGI(TAG, "announce: factory_reset: requested");
  // The device goes back to its factory PIN, so anything we remembered is now wrong.
  remember_passkey_(0);
  this->start_task_(&factory_reset_task_, ButtonConfigPhase::FACTORY_RESET);
  announce_notice_("FACTORY RESET", "the bridge connects now and resets the device, this cannot be undone",
                   "afterwards the device has to be paired again");
  publish_prov_status_("Factory reset");
  this->bridge_->request_connection(this);
}

// ==================== BTHome Sample Read ====================

void ShellyBluBtHomeDevice::trigger_bthome_sample_read() {
  if (config_phase_ != ButtonConfigPhase::NONE || prov_task_.active()) {
    ESP_LOGW(TAG, "announce: bthome_sample: busy reason=other_operation_in_progress");
    return;
  }
  ESP_LOGI(TAG, "announce: bthome_sample: requested");
  this->start_task_(&sample_read_task_, ButtonConfigPhase::BTHOME_SAMPLE);
  announce_notice_("READING THE BTHOME SAMPLE", "the bridge connects now, this can take a few seconds",
                   "the raw payload is published as hex");
  publish_prov_status_("Reading sample");
  this->bridge_->request_connection(this);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
