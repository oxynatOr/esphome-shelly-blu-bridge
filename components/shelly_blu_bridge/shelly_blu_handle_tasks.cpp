#include "shelly_blu_handle_tasks.h"

#include "esphome/components/switch/switch.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

// Same tag as the button family: these lines used to be logged by it.
static const char *const TAG = "shelly_blu_btn";

// The full byte reversal of the text form. (The buzzer and beacon constants used to be in GUID order, which
// NimBLE never matches; nothing used them until they became UUID writes.)
const uint8_t UUID_BUZZER_ENABLE_LE[16] = {0x14, 0x8e, 0x73, 0xe7, 0xc1, 0x1b, 0x86, 0xad,
                                           0x4e, 0x48, 0x80, 0x76, 0x35, 0xbf, 0x78, 0xdd};
const uint8_t UUID_BEACON_MODE_LE[16] = {0xfa, 0x5b, 0x4a, 0x49, 0x16, 0x44, 0xe1, 0xa7,
                                         0x61, 0x47, 0x2d, 0x95, 0x7e, 0x95, 0x9e, 0xcb};
const uint8_t UUID_DEVICE_TIME_LE[16] = {0xa1, 0x66, 0x99, 0x18, 0x7f, 0x3a, 0x5b, 0x94,
                                         0xd1, 0x41, 0x5e, 0x11, 0x10, 0x34, 0x6a, 0xd5};

// ==================== Buzzer / beacon ====================

void SwitchSettingTask::publish_state() const {
  if (this->entity_ != nullptr)
    this->entity_->publish_state(this->enabled_);
}

void SwitchSettingTask::on_connected(ShellyBluTaskHost &host) {
  ESP_LOGD(TAG, "config: %s: write_start state=%s", this->what_, this->desired_ ? "ENABLED" : "DISABLED");
  const uint8_t payload[1] = {static_cast<uint8_t>(this->desired_ ? 0x01 : 0x00)};
  ShellyBluTaskHost *h = &host;
  host.link().gatt_write_char(this->uuid_, payload, sizeof(payload),
                              [this, h](bool ok) { this->on_write_complete_(*h, ok); });
}

void SwitchSettingTask::on_write_complete_(ShellyBluTaskHost &host, bool success) {
  if (success) {
    this->enabled_ = this->desired_;
    this->pending_ = false;
    ESP_LOGI(TAG, "announce: %s: success state=%s", this->what_, this->enabled_ ? "on" : "off");
    this->publish_state();
    host.task_settings_changed();
  } else {
    this->pending_ = false;
    ESP_LOGE(TAG, "announce: %s: failed reason=write_failed", this->what_);
    this->publish_state();
  }

  ShellyBluTaskHost *h = &host;
  h->task_set_timeout("disconnect_after_write", 200, [h]() {
    ESP_LOGD(TAG, "Disconnecting after config write");
    h->link().disconnect();
  });
}

void SwitchSettingTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  if (this->pending_)
    this->publish_state();
  this->pending_ = false;
  host.task_finish(this, "done");
}

// ==================== Time sync ====================

void TimeSyncTask::on_connected(ShellyBluTaskHost &host) {
  if (this->time_ == nullptr) {
    ESP_LOGE(TAG, "Cannot write: time component not available!");
    host.link().disconnect();
    return;
  }

  const uint32_t timestamp = this->time_->now().timestamp;
  const uint8_t payload[4] = {static_cast<uint8_t>(timestamp & 0xFF), static_cast<uint8_t>((timestamp >> 8) & 0xFF),
                              static_cast<uint8_t>((timestamp >> 16) & 0xFF),
                              static_cast<uint8_t>((timestamp >> 24) & 0xFF)};

  ESP_LOGD(TAG, "config: time_sync: write_start timestamp=%u", (unsigned) timestamp);
  ShellyBluTaskHost *h = &host;
  host.link().gatt_write_char(UUID_DEVICE_TIME_LE, payload, sizeof(payload),
                              [this, h](bool ok) { this->on_write_complete_(*h, ok); });
}

void TimeSyncTask::on_write_complete_(ShellyBluTaskHost &host, bool success) {
  if (success) {
    ESP_LOGI(TAG, "announce: time_sync: success");
  } else {
    ESP_LOGE(TAG, "announce: time_sync: failed reason=write_failed");
  }

  ShellyBluTaskHost *h = &host;
  h->task_set_timeout("disconnect_after_write", 200, [h]() {
    ESP_LOGD(TAG, "state: disconnect_after=time_sync_write");
    h->link().disconnect();
  });
}

void TimeSyncTask::on_disconnected(ShellyBluTaskHost &host, bool expected) { host.task_finish(this, "done"); }

}  // namespace shelly_blu_bridge
}  // namespace esphome
