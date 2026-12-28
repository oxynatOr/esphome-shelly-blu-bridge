#include "shelly_blu_bt_home_device.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

bool ShellyBluBtHomeDevice::start_task_(ShellyBluTask *task, ButtonConfigPhase phase) {
  if (!runner_.start(task))
    return false;
  config_phase_ = phase;
  config_connect_failures_ = 0;
  return true;
}

// Gets the running config task its connection. A model that only accepts a connection around the moment it advertises
// (H&T, WS4: press_gate_blocks_connect = false) cannot be connected to on request, the attempt would run into the
// connect timeout; it waits for the device instead, the same way the offsets and the info read do. Returns true when it
// did, false when the caller has to announce and connect itself.
bool ShellyBluBtHomeDevice::wait_for_device_to_connect_(const char *what_for) {
  if (profile().press_gate_blocks_connect)
    return false;
  request_config_press_(what_for);
  return true;
}

void ShellyBluBtHomeDevice::task_done(ShellyBluTask *task, bool ok) {
  runner_.finish(task);
  config_phase_ = ButtonConfigPhase::NONE;
  publish_prov_status_("Idle");
}

void ShellyBluBtHomeDevice::task_settings_changed() { request_state_cache_save_(); }

// Called from the BLE task: the write to flash happens in the main loop.
void ShellyBluBtHomeDevice::task_device_reset() {
  this->defer([this]() { remember_passkey_(0); });
}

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
  if (this->wait_for_device_to_connect_("this wakes the device so it can be located"))
    return;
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
  if (!this->start_task_(&factory_reset_task_, ButtonConfigPhase::FACTORY_RESET)) {
    ESP_LOGW(TAG, "announce: factory_reset: busy reason=other_operation_in_progress");
    return;
  }
  if (this->wait_for_device_to_connect_("this wakes the device so it can be reset, which cannot be undone"))
    return;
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
  if (!this->start_task_(&sample_read_task_, ButtonConfigPhase::BTHOME_SAMPLE)) {
    ESP_LOGW(TAG, "announce: bthome_sample: busy reason=other_operation_in_progress");
    return;
  }
  if (this->wait_for_device_to_connect_("this wakes the device so its BTHome sample can be read"))
    return;
  announce_notice_("READING THE BTHOME SAMPLE", "the bridge connects now, this can take a few seconds",
                   "the raw payload is published as hex");
  publish_prov_status_("Reading sample");
  this->bridge_->request_connection(this);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
