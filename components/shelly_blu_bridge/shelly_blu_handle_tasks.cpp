#include "shelly_blu_handle_tasks.h"

#include "esphome/components/switch/switch.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/log.h"

#include "host/ble_gatt.h"
#include "host/ble_hs.h"

namespace esphome {
namespace shelly_blu_bridge {

// Same tag as the button family: these lines used to be logged by it.
static const char *const TAG = "shelly_blu_btn";

// ==================== Buzzer / beacon ====================

void SwitchSettingTask::publish_state() const {
  if (this->entity_ != nullptr)
    this->entity_->publish_state(this->enabled_);
}

void SwitchSettingTask::on_connected(ShellyBluTaskHost &host) {
  this->host_ = &host;
  if (this->discovery_started_) {
    ESP_LOGD(TAG, "ble: discovery_complete discovered=%d", this->handle_ != 0 ? 1 : 0);
    this->discovery_started_ = false;
    ESP_LOGD(TAG, "Discovering %s characteristic (handles 0x0015-0x002F)", this->what_);
    discover_characteristic(host.link(), this->job_, this->uuid_, &this->handle_, 21, 47,
                            &SwitchSettingTask::discovery_trampoline_, this);
  } else {
    ESP_LOGD(TAG, "config: %s: connected discovery_start=true", this->what_);
    this->discovery_started_ = true;
    host.link().exchange_mtu();
  }
}

void SwitchSettingTask::discovery_trampoline_(void *user_data, bool found) {
  static_cast<SwitchSettingTask *>(user_data)->on_discovery_complete_(found);
}

void SwitchSettingTask::on_discovery_complete_(bool found) {
  if (found && this->handle_ != 0) {
    ESP_LOGD(TAG, "config: %s: write_start handle=%d", this->what_, this->handle_);
    this->write_();
  } else {
    ESP_LOGE(TAG, "announce: %s: failed reason=char_not_found", this->what_);
    this->host_->link().disconnect();
  }
}

int SwitchSettingTask::write_cb_(uint16_t conn_handle, const struct ble_gatt_error *error,
                                 struct ble_gatt_attr *attr, void *arg) {
  static_cast<SwitchSettingTask *>(arg)->on_write_complete_(error->status == 0);
  return 0;
}

void SwitchSettingTask::write_() {
  if (this->handle_ == 0) {
    ESP_LOGE(TAG, "Cannot write: %s characteristic handle not set!", this->what_);
    this->host_->link().disconnect();
    return;
  }

  ESP_LOGD(TAG, "config: %s: write_payload state=%s handle=0x%04X", this->what_,
           this->desired_ ? "ENABLED" : "DISABLED", this->handle_);

  uint8_t payload[1] = {static_cast<uint8_t>(this->desired_ ? 0x01 : 0x00)};
  int rc = ble_gattc_write_flat(this->host_->link().get_conn_handle(), this->handle_, payload, sizeof(payload),
                                &SwitchSettingTask::write_cb_, this);
  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to start %s write: rc=%d", this->what_, rc);
    this->host_->link().disconnect();
  }
}

void SwitchSettingTask::on_write_complete_(bool success) {
  if (success) {
    this->enabled_ = this->desired_;
    this->pending_ = false;
    ESP_LOGI(TAG, "announce: %s: success state=%s", this->what_, this->enabled_ ? "on" : "off");
    this->publish_state();
    this->host_->task_settings_changed();
  } else {
    this->pending_ = false;
    ESP_LOGE(TAG, "announce: %s: failed reason=write_failed handle=%d", this->what_, this->handle_);
    this->publish_state();
  }

  ShellyBluTaskHost *host = this->host_;
  host->task_set_timeout("disconnect_after_write", 200, [host]() {
    ESP_LOGD(TAG, "Disconnecting after config write");
    host->link().disconnect();
  });
}

void SwitchSettingTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  if (this->pending_)
    this->publish_state();
  this->pending_ = false;
  this->discovery_started_ = false;
  this->handle_ = 0;
  host.task_finish(this, "done");
}

// ==================== Time sync ====================

void TimeSyncTask::on_connected(ShellyBluTaskHost &host) {
  this->host_ = &host;
  if (this->discovery_started_) {
    ESP_LOGD(TAG, "ble: discovery_complete discovered=%d", this->handle_ != 0 ? 1 : 0);
    this->discovery_started_ = false;
    ESP_LOGD(TAG, "ble: discover_time_char start range=21-47");
    discover_characteristic(host.link(), this->job_, "d56a3410-115e-41d1-945b-3a7f189966a1", &this->handle_, 21, 47,
                            &TimeSyncTask::discovery_trampoline_, this);
  } else {
    ESP_LOGD(TAG, "config: time_sync: connected discovery_start=true");
    this->discovery_started_ = true;
    host.link().exchange_mtu();
  }
}

void TimeSyncTask::discovery_trampoline_(void *user_data, bool found) {
  static_cast<TimeSyncTask *>(user_data)->on_discovery_complete_(found);
}

void TimeSyncTask::on_discovery_complete_(bool found) {
  if (found && this->handle_ != 0) {
    ESP_LOGD(TAG, "config: time_sync: char_ready handle=%d", this->handle_);
    this->write_();
  } else {
    ESP_LOGE(TAG, "announce: time_sync: failed reason=time_char_not_found");
    this->host_->link().disconnect();
  }
}

int TimeSyncTask::write_cb_(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                            void *arg) {
  static_cast<TimeSyncTask *>(arg)->on_write_complete_(error->status == 0);
  return 0;
}

void TimeSyncTask::write_() {
  if (this->handle_ == 0) {
    ESP_LOGE(TAG, "Cannot write: time characteristic handle not set!");
    this->host_->link().disconnect();
    return;
  }

  if (this->time_ == nullptr) {
    ESP_LOGE(TAG, "Cannot write: time component not available!");
    this->host_->link().disconnect();
    return;
  }

  auto now = this->time_->now();
  uint32_t timestamp = now.timestamp;

  uint8_t payload[4];
  payload[0] = (timestamp >> 0) & 0xFF;
  payload[1] = (timestamp >> 8) & 0xFF;
  payload[2] = (timestamp >> 16) & 0xFF;
  payload[3] = (timestamp >> 24) & 0xFF;

  ESP_LOGD(TAG, "config: time_sync: write_start timestamp=%u handle=%d", (unsigned) timestamp, this->handle_);

  int rc = ble_gattc_write_flat(this->host_->link().get_conn_handle(), this->handle_, payload, sizeof(payload),
                                &TimeSyncTask::write_cb_, this);
  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to start time write: rc=%d", rc);
    this->host_->link().disconnect();
  }
}

void TimeSyncTask::on_write_complete_(bool success) {
  if (success) {
    ESP_LOGI(TAG, "announce: time_sync: success");
  } else {
    ESP_LOGE(TAG, "announce: time_sync: failed reason=write_failed handle=%d", this->handle_);
  }

  ShellyBluTaskHost *host = this->host_;
  host->task_set_timeout("disconnect_after_write", 200, [host]() {
    ESP_LOGD(TAG, "state: disconnect_after=time_sync_write");
    host->link().disconnect();
  });
}

void TimeSyncTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  this->discovery_started_ = false;
  this->handle_ = 0;
  host.task_finish(this, "done");
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
