#include "shelly_blu_basic_tasks.h"
#include "common_format.h"

#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

// Same tag as the button family: these lines used to be logged by it.
static const char *const TAG = "shelly_blu_btn";

// ==================== Factory reset ====================

void FactoryResetTask::on_connected(ShellyBluTaskHost &host) {
  // Spec table says 1; observed firmware behavior uses 0x03. Keep observed value.
  const uint8_t data[1] = {0x03};
  ESP_LOGD(TAG, "config: factory_reset: write_start value=0x03");
  ShellyBluTaskHost *h = &host;
  host.link().gatt_write_char(UUID_FACTORY_RESET_LE, data, 1, [this, h](bool ok) {
    if (!ok) {
      ESP_LOGE(TAG, "announce: factory_reset: failed reason=write_failed");
      h->task_done(this, false);
      h->link().disconnect();
      return;
    }
    this->written_ = true;
    h->task_device_reset();
    // Device resets and drops the link with an expected Status 19; do not disconnect here.
    ESP_LOGI(TAG, "announce: factory_reset: command_sent waiting_for=status_19");
  });
}

void FactoryResetTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  if (!this->written_) {
    host.task_fail(this, "the connection ended before the device confirmed the reset",
                   "try again; if the device was reset all the same, set ble_passkey to its factory PIN to pair it");
    return;
  }
  // Disconnect (typically expected Status 19) completes the factory reset.
  host.task_finish(this, "done");
}

bool FactoryResetTask::on_status_19(ShellyBluTaskHost &host) {
  // Factory reset makes the device reset and drop the link with Status 19: expected, but only after the command.
  if (!this->written_)
    return false;
  ESP_LOGI(TAG, "announce: factory_reset: status_19_expected confirmed");
  return true;
}

// ==================== BTHome sample read ====================

void SampleReadTask::on_connected(ShellyBluTaskHost &host) {
  ESP_LOGD(TAG, "config: bthome_sample: read_start");
  ShellyBluTaskHost *h = &host;
  host.link().gatt_read_char(UUID_BTHOME_SAMPLE_LE, [this, h](bool ok, const uint8_t *data, uint16_t len) {
    if (!ok || data == nullptr || len == 0) {
      ESP_LOGE(TAG, "announce: bthome_sample: failed reason=read_failed");
    } else {
      std::string hex = hex_string(data, len);
      ESP_LOGI(TAG, "announce: bthome_sample: success bytes=%u value=%s", len, hex.c_str());
      if (this->sensor_ != nullptr)
        h->task_defer([this, hex]() { this->sensor_->publish_state(hex); });
    }
    h->task_done(this, true);
    h->link().disconnect();
  });
}

void SampleReadTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  host.task_finish(this, "done");
}

// ==================== Locate ====================

void LocateTask::on_connected(ShellyBluTaskHost &host) {
  // UUID-based GATT write (server-side filtered discovery) is more robust than the
  // full-range disc_all_chrs path; matches factory_reset / bthome_sample.
  const uint8_t data[1] = {0x01};
  ESP_LOGD(TAG, "config: locate: write_start");
  ShellyBluTaskHost *h = &host;
  host.link().gatt_write_char(UUID_LOCATE_TRIGGER_LE, data, 1, [this, h](bool ok) {
    if (ok) {
      ESP_LOGI(TAG, "announce: locate: success duration_s=30");
    } else {
      ESP_LOGE(TAG, "announce: locate: failed reason=write_failed");
      ESP_LOGW(TAG, "hint: the device refused the write: it may have no locate function (the Wall Switch 4 has none)");
    }
    h->task_done(this, ok);
    h->task_set_timeout("disconnect_after_locate", 500, [h]() {
      ESP_LOGD(TAG, "state: disconnect_after=locate_write");
      h->link().disconnect();
    });
  });
}

void LocateTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  host.task_finish(this, "done");
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
