#include "shelly_blu_tasks.h"

#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

// Same tag as the button family: these lines used to be logged by it.
static const char *const TAG = "shelly_blu_btn";

// 5b026510-4088-c297-46d8-be6c736a087b (little-endian)
static const uint8_t UUID_LOCATE_TRIGGER_LE[16] = {
  0x7b, 0x08, 0x6a, 0x73, 0x6c, 0xbe, 0xd8, 0x46,
  0x97, 0xc2, 0x88, 0x40, 0x10, 0x65, 0x02, 0x5b
};
// b0a7e40f-2b87-49db-801c-eb3686a24bdb (little-endian)
static const uint8_t UUID_FACTORY_RESET_LE[16] = {
  0xdb, 0x4b, 0xa2, 0x86, 0x36, 0xeb, 0x1c, 0x80,
  0xdb, 0x49, 0x87, 0x2b, 0x0f, 0xe4, 0xa7, 0xb0
};
// d52246df-98ac-4d21-be1b-70d5f66a5ddb (little-endian)
static const uint8_t UUID_BTHOME_SAMPLE_LE[16] = {
  0xdb, 0x5d, 0x6a, 0xf6, 0xd5, 0x70, 0x1b, 0xbe,
  0x21, 0x4d, 0xac, 0x98, 0xdf, 0x46, 0x22, 0xd5
};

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
    // Device resets and drops the link with an expected Status 19; do not disconnect here.
    ESP_LOGI(TAG, "announce: factory_reset: command_sent waiting_for=status_19");
  });
}

void FactoryResetTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  // Disconnect (typically expected Status 19) completes the factory reset.
  host.task_finish(this, "done");
}

bool FactoryResetTask::on_status_19(ShellyBluTaskHost &host) {
  // Factory reset makes the device reset and drop the link with Status 19: expected.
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
      std::string hex = esphome::format_hex(data, len);
      ESP_LOGI(TAG, "announce: bthome_sample: success bytes=%u value=%s", len, hex.c_str());
      if (this->sensor_ != nullptr)
        this->sensor_->publish_state(hex);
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
