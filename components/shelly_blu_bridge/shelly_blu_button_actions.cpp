#include "shelly_blu_button.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

#include "host/ble_gatt.h"
#include "host/ble_hs.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

static int button_time_write_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);
  button->on_time_write_complete(error->status == 0);
  return 0;
}

void ShellyBluButton::trigger_time_sync() {
  if (!time_comp_) {
    ESP_LOGW(TAG, "announce: time_sync: failed reason=time_component_missing");
    ESP_LOGW(TAG, "hint: set time_id in shelly_blu_button1 YAML config");
    return;
  }

  auto now = time_comp_->now();
  if (!now.is_valid()) {
    ESP_LOGW(TAG, "announce: time_sync: failed reason=time_not_synced");
    ESP_LOGW(TAG, "hint: wait for SNTP sync and retry");
    return;
  }

  // No press gate here, and there never was one: SYNC_TIME connects straight away. The
  // "press the button" banner this used to print was simply wrong — nothing waited for
  // the press, and nothing would have timed out if it never came.
  ESP_LOGI(TAG, "config: time_sync requested timestamp=%u", (unsigned) now.timestamp);

  config_phase_ = ButtonConfigPhase::SYNC_TIME;
  this->bridge_->request_connection(this);
}

void ShellyBluButton::write_time_sync() {
  if (time_char_handle_ == 0) {
    ESP_LOGE(TAG, "Cannot write: time characteristic handle not set!");
    this->bridge_->disconnect();
    return;
  }

  if (!time_comp_) {
    ESP_LOGE(TAG, "Cannot write: time component not available!");
    this->bridge_->disconnect();
    return;
  }

  auto now = time_comp_->now();
  uint32_t timestamp = now.timestamp;

  uint8_t payload[4];
  payload[0] = (timestamp >> 0) & 0xFF;
  payload[1] = (timestamp >> 8) & 0xFF;
  payload[2] = (timestamp >> 16) & 0xFF;
  payload[3] = (timestamp >> 24) & 0xFF;

  ESP_LOGD(TAG, "config: time_sync: write_start timestamp=%u handle=%d",
           (unsigned) timestamp,
           time_char_handle_);

  int rc = ble_gattc_write_flat(
    this->bridge_->get_conn_handle(),
    time_char_handle_,
    payload,
    sizeof(payload),
    button_time_write_cb,
    this
  );

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to start time write: rc=%d", rc);
    this->bridge_->disconnect();
  }
}

static void time_discovery_complete_trampoline(void *user_data, bool found) {
  static_cast<ShellyBluButton *>(user_data)->on_time_discovery_complete(found);
}

void ShellyBluButton::discover_time_characteristic() {
  ESP_LOGD(TAG, "ble: discover_time_char start range=21-47");
  discover_characteristic_("d56a3410-115e-41d1-945b-3a7f189966a1",
                            &time_char_handle_, 21, 47,
                            time_discovery_complete_trampoline, this);
}

void ShellyBluButton::on_time_discovery_complete(bool found) {
  if (found && time_char_handle_ != 0) {
    ESP_LOGD(TAG, "config: time_sync: char_ready handle=%d", time_char_handle_);
    write_time_sync();
  } else {
    ESP_LOGE(TAG, "announce: time_sync: failed reason=time_char_not_found");
    this->bridge_->disconnect();
  }
}

void ShellyBluButton::on_time_write_complete(bool success) {
  if (success) {
    ESP_LOGI(TAG, "announce: time_sync: success");
  } else {
    ESP_LOGE(TAG, "announce: time_sync: failed reason=write_failed handle=%d", time_char_handle_);
  }

  this->set_timeout("disconnect_after_write", 200, [this]() {
    ESP_LOGD(TAG, "state: disconnect_after=time_sync_write");
    this->bridge_->disconnect();
  });
}

void ShellyBluButton::trigger_locate() {
  if (!beacon_enabled_) {
    ESP_LOGW(TAG, "announce: locate: failed reason=beacon_disabled");
    ESP_LOGW(TAG, "hint: enable beacon mode and confirm with button press");
    return;
  }

  ESP_LOGI(TAG, "announce: locate: requested");
  ESP_LOGI(TAG, "announce: locate: start beacon_enabled=true");

  config_phase_ = ButtonConfigPhase::LOCATE;
  this->bridge_->request_connection(this);
}

void ShellyBluButton::handle_locate_() {
  // UUID-based GATT write (server-side filtered discovery) is more robust than the
  // full-range disc_all_chrs path; matches factory_reset / bthome_sample.
  const uint8_t data[1] = {0x01};
  ESP_LOGD(TAG, "config: locate: write_start");
  this->bridge_->gatt_write_char(UUID_LOCATE_TRIGGER_LE, data, 1, [this](bool ok) {
    if (ok) {
      ESP_LOGI(TAG, "announce: locate: success duration_s=30");
    } else {
      ESP_LOGE(TAG, "announce: locate: failed reason=write_failed");
    }
    config_phase_ = ButtonConfigPhase::NONE;
    this->set_timeout("disconnect_after_locate", 500, [this]() {
      ESP_LOGD(TAG, "state: disconnect_after=locate_write");
      this->bridge_->disconnect();
    });
  });
}

// ==================== Factory Reset ====================

void ShellyBluButton::trigger_factory_reset() {
  if (config_phase_ != ButtonConfigPhase::NONE || prov_phase_ != ProvPhase::NONE) {
    ESP_LOGW(TAG, "announce: factory_reset: busy reason=other_operation_in_progress");
    return;
  }
  ESP_LOGI(TAG, "announce: factory_reset: requested");
  // The device goes back to its factory PIN, so anything we remembered is now wrong.
  remember_passkey_(0);
  config_phase_ = ButtonConfigPhase::FACTORY_RESET;
  this->bridge_->request_connection(this);
}

void ShellyBluButton::handle_factory_reset_() {
  // Spec table says 1; observed firmware behavior uses 0x03. Keep observed value.
  const uint8_t data[1] = {0x03};
  ESP_LOGD(TAG, "config: factory_reset: write_start value=0x03");
  this->bridge_->gatt_write_char(UUID_FACTORY_RESET_LE, data, 1, [this](bool ok) {
    if (!ok) {
      ESP_LOGE(TAG, "announce: factory_reset: failed reason=write_failed");
      config_phase_ = ButtonConfigPhase::NONE;
      this->bridge_->disconnect();
      return;
    }
    // Device resets and drops the link with an expected Status 19; do not disconnect here.
    ESP_LOGI(TAG, "announce: factory_reset: command_sent waiting_for=status_19");
  });
}

// ==================== BTHome Sample Read ====================

void ShellyBluButton::trigger_bthome_sample_read() {
  if (config_phase_ != ButtonConfigPhase::NONE || prov_phase_ != ProvPhase::NONE) {
    ESP_LOGW(TAG, "announce: bthome_sample: busy reason=other_operation_in_progress");
    return;
  }
  ESP_LOGI(TAG, "announce: bthome_sample: requested");
  config_phase_ = ButtonConfigPhase::BTHOME_SAMPLE;
  this->bridge_->request_connection(this);
}

void ShellyBluButton::handle_bthome_sample_read_() {
  ESP_LOGD(TAG, "config: bthome_sample: read_start");
  this->bridge_->gatt_read_char(UUID_BTHOME_SAMPLE_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
    if (!ok || data == nullptr || len == 0) {
      ESP_LOGE(TAG, "announce: bthome_sample: failed reason=read_failed");
    } else {
      std::string hex = esphome::format_hex(data, len);
      ESP_LOGI(TAG, "announce: bthome_sample: success bytes=%u value=%s", len, hex.c_str());
      if (bthome_sample_sensor_ != nullptr)
        bthome_sample_sensor_->publish_state(hex);
    }
    config_phase_ = ButtonConfigPhase::NONE;
    this->bridge_->disconnect();
  });
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
