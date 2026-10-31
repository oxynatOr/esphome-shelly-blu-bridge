#include "shelly_blu_button.h"
#include "esphome/core/log.h"

#include "host/ble_gatt.h"
#include "host/ble_hs.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

static int button_buzzer_write_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);
  button->on_buzzer_write_complete(error->status == 0);
  return 0;
}

void ShellyBluButton::set_buzzer_enabled(bool enabled) {
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  desired_buzzer_enabled_ = enabled;
  pending_buzzer_write_ = true;

  ESP_LOGD(TAG, "config: buzzer requested target=%s", enabled ? "on" : "off");
  config_phase_ = ButtonConfigPhase::BUZZER;
  request_config_press_("this confirms the buzzer change");
}

void ShellyBluButton::write_buzzer_config() {
  if (buzzer_char_handle_ == 0) {
    ESP_LOGE(TAG, "Cannot write: buzzer characteristic handle not set!");
    this->bridge_->disconnect();
    return;
  }

  ESP_LOGD(TAG, "config: buzzer: write_payload state=%s handle=0x%04X",
           desired_buzzer_enabled_ ? "ENABLED" : "DISABLED",
           buzzer_char_handle_);

  uint8_t payload[1] = {static_cast<uint8_t>(desired_buzzer_enabled_ ? 0x01 : 0x00)};
  int rc = ble_gattc_write_flat(
    this->bridge_->get_conn_handle(),
    buzzer_char_handle_,
    payload,
    sizeof(payload),
    button_buzzer_write_cb,
    this
  );

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to start buzzer write: rc=%d", rc);
    this->bridge_->disconnect();
  }
}

static void buzzer_discovery_complete_trampoline(void *user_data, bool found) {
  static_cast<ShellyBluButton *>(user_data)->on_buzzer_discovery_complete(found);
}

void ShellyBluButton::discover_buzzer_characteristic() {
  ESP_LOGD(TAG, "Discovering buzzer characteristic (handles 0x0015-0x002F)");
  discover_characteristic_("dd78bf35-7680-484e-ad86-1bc1e7738e14",
                            &buzzer_char_handle_, 21, 47,
                            buzzer_discovery_complete_trampoline, this);
}

void ShellyBluButton::on_buzzer_discovery_complete(bool found) {
  if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    if (found) {
      ESP_LOGD(TAG, "ble: buzzer_char_ready handle=%d", buzzer_char_handle_);
    } else {
      ESP_LOGW(TAG, "ble: buzzer_char_not_found skipped=true");
    }
    return;
  }

  if (found && buzzer_char_handle_ != 0) {
    ESP_LOGD(TAG, "config: buzzer: write_start handle=%d",
             buzzer_char_handle_);
    write_buzzer_config();
  } else {
    ESP_LOGE(TAG, "announce: buzzer: failed reason=char_not_found");
    this->bridge_->disconnect();
  }
}

void ShellyBluButton::on_buzzer_write_complete(bool success) {
  if (success) {
    buzzer_enabled_ = desired_buzzer_enabled_;
    pending_buzzer_write_ = false;
    ESP_LOGI(TAG, "announce: buzzer: success state=%s", buzzer_enabled_ ? "on" : "off");
    if (buzzer_switch_entity_ != nullptr)
      buzzer_switch_entity_->publish_state(buzzer_enabled_);
    save_state_cache_();
  } else {
    pending_buzzer_write_ = false;
    ESP_LOGE(TAG, "announce: buzzer: failed reason=write_failed handle=%d", buzzer_char_handle_);
    if (buzzer_switch_entity_ != nullptr)
      buzzer_switch_entity_->publish_state(buzzer_enabled_);
  }

  this->set_timeout("disconnect_after_write", 200, [this]() {
    ESP_LOGD(TAG, "Disconnecting after config write");
    this->bridge_->disconnect();
  });
}

static int button_beacon_write_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);
  button->on_beacon_write_complete(error->status == 0);
  return 0;
}

void ShellyBluButton::set_beacon_enabled(bool enabled) {
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  desired_beacon_enabled_ = enabled;
  pending_beacon_write_ = true;

  ESP_LOGD(TAG, "config: beacon requested target=%s", enabled ? "on" : "off");
  config_phase_ = ButtonConfigPhase::BEACON;
  request_config_press_("this confirms the beacon change");
}

void ShellyBluButton::write_beacon_config() {
  if (beacon_char_handle_ == 0) {
    ESP_LOGE(TAG, "Cannot write: beacon characteristic handle not set!");
    this->bridge_->disconnect();
    return;
  }

  ESP_LOGD(TAG, "config: beacon: write_payload state=%s handle=0x%04X",
           desired_beacon_enabled_ ? "ENABLED" : "DISABLED",
           beacon_char_handle_);

  uint8_t payload[1] = {static_cast<uint8_t>(desired_beacon_enabled_ ? 0x01 : 0x00)};
  int rc = ble_gattc_write_flat(
    this->bridge_->get_conn_handle(),
    beacon_char_handle_,
    payload,
    sizeof(payload),
    button_beacon_write_cb,
    this
  );

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to start beacon write: rc=%d", rc);
    this->bridge_->disconnect();
  }
}

static void beacon_discovery_complete_trampoline(void *user_data, bool found) {
  static_cast<ShellyBluButton *>(user_data)->on_beacon_discovery_complete(found);
}

void ShellyBluButton::discover_beacon_characteristic() {
  ESP_LOGD(TAG, "Discovering beacon characteristic (handles 0x0015-0x002F)");
  discover_characteristic_("cb9e957e-952d-4761-a7e1-4416494a5bfa",
                            &beacon_char_handle_, 21, 47,
                            beacon_discovery_complete_trampoline, this);
}

void ShellyBluButton::on_beacon_discovery_complete(bool found) {
  if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    if (found) {
      ESP_LOGD(TAG, "ble: beacon_char_ready handle=%d", beacon_char_handle_);
    } else {
      ESP_LOGW(TAG, "ble: beacon_char_not_found skipped=true");
    }
    return;
  }

  if (found && beacon_char_handle_ != 0) {
    ESP_LOGD(TAG, "config: beacon: write_start handle=%d",
             beacon_char_handle_);
    write_beacon_config();
  } else {
    ESP_LOGE(TAG, "announce: beacon: failed reason=char_not_found");
    this->bridge_->disconnect();
  }
}

void ShellyBluButton::on_beacon_write_complete(bool success) {
  if (success) {
    beacon_enabled_ = desired_beacon_enabled_;
    pending_beacon_write_ = false;
    ESP_LOGI(TAG, "announce: beacon: success state=%s", beacon_enabled_ ? "on" : "off");
    if (beacon_switch_entity_ != nullptr)
      beacon_switch_entity_->publish_state(beacon_enabled_);
    save_state_cache_();
  } else {
    pending_beacon_write_ = false;
    ESP_LOGE(TAG, "announce: beacon: failed reason=write_failed handle=%d", beacon_char_handle_);
    if (beacon_switch_entity_ != nullptr)
      beacon_switch_entity_->publish_state(beacon_enabled_);
  }

  this->set_timeout("disconnect_after_write", 200, [this]() {
    ESP_LOGD(TAG, "Disconnecting after config write");
    this->bridge_->disconnect();
  });
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
