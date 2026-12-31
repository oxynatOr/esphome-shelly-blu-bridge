#include "shelly_blu_door_window_zb.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_door_window_zb {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_dw_zb";

void ShellyBluDoorWindowZb::setup() {
  ShellyBluBtHomeDevice::setup();
  // Only published on a failed verification, which a correct key never causes. Without a first value Home Assistant
  // shows "unknown" for as long as everything is fine.
  if (this->mic_failures_sensor_ != nullptr)
    this->mic_failures_sensor_->publish_state(this->mic_failures_);
  // Counts from boot: a device that never shows up is stale after the same time as one that went quiet.
  this->last_frame_ms_ = millis();
  if (this->stale_timeout_ms_ > 0)
    this->set_interval("dw_zb_stale_check", 10000, [this]() { this->check_stale_(); });
}

// ==================== Availability ====================

void ShellyBluDoorWindowZb::mark_alive_() {
  this->last_frame_ms_ = millis();
  if (this->stale_) {
    this->stale_ = false;
    ESP_LOGI(TAG, "announce: stale: cleared, the device is sending again");
    // The base only publishes the battery when it changes, so bring the last value back by hand.
    if (this->battery_sensor_out_ != nullptr && !std::isnan(this->get_battery()))
      this->battery_sensor_out_->publish_state(this->get_battery());
  }
  if (this->connectivity_sensor_ != nullptr &&
      (!this->connectivity_sensor_->has_state() || !this->connectivity_sensor_->state))
    this->connectivity_sensor_->publish_state(true);
}

void ShellyBluDoorWindowZb::check_stale_() {
  if (this->stale_)
    return;
  const uint32_t silent_ms = millis() - this->last_frame_ms_;
  if (silent_ms < this->stale_timeout_ms_)
    return;
  this->stale_ = true;
  ESP_LOGW(TAG, "announce: stale: no advertisement for %u s, publishing the states as unknown",
           (unsigned) (silent_ms / 1000));
  // A window that is shown as closed although nobody knows is worse than an unknown one.
  if (this->window_sensor_ != nullptr)
    this->window_sensor_->invalidate_state();
  if (this->rotation_sensor_ != nullptr)
    this->rotation_sensor_->publish_state(NAN);
  if (this->light_level_sensor_ != nullptr)
    this->light_level_sensor_->publish_state("unknown");
  if (this->battery_sensor_out_ != nullptr)
    this->battery_sensor_out_->publish_state(NAN);
  if (this->connectivity_sensor_ != nullptr)
    this->connectivity_sensor_->publish_state(false);
}

// ==================== Pairing ====================

void ShellyBluDoorWindowZb::announce_provisioning_instructions_() {
  this->announce_action_("PUT THE DOOR/WINDOW SENSOR INTO PAIRING MODE NOW", "PRESS THE BUTTON 4 TIMES",
                         "press the button 4 times, or hold it for 10 s",
                         "the LED blinks every 2 s; the bridge notices by itself and carries on",
                         PROV_PAIRING_MODE_TIMEOUT_MS, /*step=*/1);
}

// ==================== Settings and device info ====================

bool ShellyBluDoorWindowZb::session_busy_() const {
  return this->get_config_phase_() != ButtonConfigPhase::NONE || this->get_prov_phase_() != ProvPhase::NONE ||
         this->is_waiting_for_button_press_();
}

void ShellyBluDoorWindowZb::write_setting(uint8_t idx, uint16_t value) {
  if (idx >= SETTING_COUNT || !this->has_setting_(idx))
    return;
  const SettingDef &def = SETTINGS[idx];
  if (value > def.max) {
    ESP_LOGW(TAG, "settings: %s=%u is out of range (0 to %u)", def.conf, (unsigned) value, (unsigned) def.max);
    this->publish_settings_();
    return;
  }
  // Still waiting for the device to show up: the change goes out on the same connection.
  const bool join = this->get_config_phase_() == ButtonConfigPhase::DEVICE_SETTINGS &&
                    this->is_waiting_for_button_press_();
  if (!join) {
    if (this->session_busy_()) {
      ESP_LOGW(TAG, "settings: busy, another operation is in progress; %s was not changed", def.conf);
      this->publish_settings_();
      return;
    }
    this->pending_ = 0;
    this->read_info_ = false;
  }
  this->pending_ |= (uint8_t) (1u << idx);
  this->pending_values_[idx] = value;
  ESP_LOGD(TAG, "settings: requested %s=%u%s", def.conf, (unsigned) value, join ? " (joins the waiting request)" : "");
  if (join)
    return;
  this->begin_device_settings_();
  this->request_config_press_("this wakes the device so the setting can be written");
}

void ShellyBluDoorWindowZb::trigger_device_info_read() {
  if (this->get_config_phase_() == ButtonConfigPhase::DEVICE_SETTINGS && this->is_waiting_for_button_press_()) {
    this->read_info_ = true;  // joins the waiting request
    return;
  }
  if (this->session_busy_()) {
    ESP_LOGW(TAG, "device_info: busy, another operation is in progress");
    return;
  }
  this->pending_ = 0;
  this->read_info_ = true;
  this->begin_device_settings_();
  this->request_config_press_("this wakes the device so it can be read");
}

void ShellyBluDoorWindowZb::on_device_settings_connected_() {
  // Runs in the BLE task. Each step starts from the main loop: a GATT callback must not start the next operation
  // itself, the bridge reuses the very callback object that is still executing. A session that hangs is ended by the
  // base (CONFIG_SESSION_TIMEOUT_MS).
  this->defer([this]() {
    this->session_ok_ = true;
    this->firmware_text_[0] = 0;
    this->have_bootloader_mac_ = false;
    this->device_time_s_ = 0;
    this->key_check_ = -1;
    this->step_ = Step::WRITE_SETTING;
    this->step_idx_ = 0;
    this->run_step_();
  });
}

void ShellyBluDoorWindowZb::run_step_() {
  if (this->get_config_phase_() != ButtonConfigPhase::DEVICE_SETTINGS)
    return;  // the link is gone already
  while (this->step_ != Step::DONE) {
    const Step now = this->step_;
    const uint8_t idx = this->step_idx_;
    const bool per_setting = now == Step::WRITE_SETTING || now == Step::READ_SETTING;
    if (per_setting && idx + 1 < SETTING_COUNT) {
      this->step_idx_++;
    } else {
      this->step_idx_ = 0;
      this->step_ = (Step) ((uint8_t) now + 1);
    }

    switch (now) {
      case Step::WRITE_SETTING: {
        if ((this->pending_ & (1u << idx)) == 0)
          continue;
        const SettingDef &def = SETTINGS[idx];
        uint8_t data[2];
        const uint8_t size = encode_setting(def, this->pending_values_[idx], data);
        ESP_LOGD(TAG, "settings: write %s=%u", def.conf, (unsigned) this->pending_values_[idx]);
        this->get_bridge()->gatt_write_char(def.uuid_le, data, size, [this, idx](bool ok) {
          if (!ok) {
            this->session_ok_ = false;
            ESP_LOGE(TAG, "announce: settings: failed reason=write_rejected setting=%s", SETTINGS[idx].conf);
          }
          this->defer([this]() { this->run_step_(); });
        });
        return;
      }
      case Step::FIRMWARE:
        if (!this->read_info_)
          continue;
        this->read_(true, 0x2A26, nullptr, now, 0);
        return;
      case Step::BOOTLOADER_MAC:
        if (!this->read_info_)
          continue;
        this->read_(true, 0x2A03, nullptr, now, 0);
        return;
      case Step::KEY:
        if (!this->read_info_)
          continue;
        this->read_(false, 0, UUID_ENC_KEY_LE, now, 0);
        return;
      case Step::TIME:
        if (!this->read_info_)
          continue;
        this->read_(false, 0, UUID_DEVICE_TIME_LE, now, 0);
        return;
      case Step::BEACON:
        if (!this->read_info_)
          continue;
        this->read_(false, 0, UUID_BEACON_MODE_LE, now, 0);
        return;
      case Step::READ_SETTING:
        if (!this->has_setting_(idx))
          continue;
        this->read_(false, 0, SETTINGS[idx].uuid_le, now, idx);
        return;
      case Step::DONE:
        break;
    }
  }
  this->log_session_result_();
  this->get_bridge()->disconnect();
}

void ShellyBluDoorWindowZb::read_(bool uuid16, uint16_t uuid16_value, const uint8_t *uuid128_le, Step which, uint8_t idx) {
  auto cb = [this, which, idx](bool ok, const uint8_t *data, uint16_t len) {
    if (ok && data != nullptr) {
      this->handle_read_(which, idx, data, len);
    } else {
      this->session_ok_ = false;
      ESP_LOGW(TAG, "announce: device_info: read_failed step=%u setting=%s", (unsigned) which,
               which == Step::READ_SETTING ? SETTINGS[idx].conf : "-");
    }
    this->defer([this]() { this->run_step_(); });
  };
  if (uuid16) {
    this->get_bridge()->gatt_read_uuid16(uuid16_value, std::move(cb));
  } else {
    this->get_bridge()->gatt_read_uuid128(uuid128_le, std::move(cb));
  }
}

// In the BLE task: only stores, the entities are published when the session has ended.
void ShellyBluDoorWindowZb::handle_read_(Step which, uint8_t idx, const uint8_t *data, uint16_t len) {
  switch (which) {
    case Step::FIRMWARE: {
      const uint16_t max_len = (uint16_t) (sizeof(this->firmware_text_) - 1);
      const uint16_t n = len < max_len ? len : max_len;
      memcpy(this->firmware_text_, data, n);
      this->firmware_text_[n] = 0;
      break;
    }
    case Step::BOOTLOADER_MAC:
      if (len >= 6) {
        memcpy(this->bootloader_mac_, data, 6);
        this->have_bootloader_mac_ = true;
      }
      break;
    case Step::KEY:
      if (len == 16) {
        const uint8_t *stored = this->get_encryption_key();
        // The key itself is never printed; only whether it is the one we hold.
        this->key_check_ = is_zero_key(data) ? 3 : (stored == nullptr ? 2 : (memcmp(stored, data, 16) == 0 ? 1 : 0));
      }
      break;
    case Step::TIME:
      if (len >= 4) {
        this->device_time_s_ = (uint32_t) data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) |
                               ((uint32_t) data[3] << 24);
      }
      break;
    case Step::BEACON:
      if (len >= 1) {
        const bool enabled = data[0] != 0;
        this->defer([this, enabled]() {
          this->beacon_task_.restore(enabled);
          this->beacon_task_.publish_state();
          this->save_state_cache_();
        });
      }
      break;
    case Step::READ_SETTING: {
      uint16_t value = 0;
      if (decode_setting(SETTINGS[idx], data, len, value)) {
        this->values_[idx] = value;
        this->known_ |= (uint8_t) (1u << idx);
      } else {
        this->session_ok_ = false;
        ESP_LOGW(TAG, "settings: %s has an unexpected length %u", SETTINGS[idx].conf, (unsigned) len);
      }
      break;
    }
    default:
      break;
  }
}

void ShellyBluDoorWindowZb::log_session_result_() {
  if (this->read_info_) {
    static const char *const KEY_CHECK[] = {"differs_from_stored", "matches_stored", "no_stored_key", "all_zero"};
    ESP_LOGI(TAG, "announce: device_info: firmware=%s bootloader_mac=%s device_time_s=%u beacon=%s key_on_device=%s",
             this->firmware_text_[0] != 0 ? this->firmware_text_ : "?",
             this->have_bootloader_mac_ ? format_mac(this->bootloader_mac_).c_str() : "?",
             (unsigned) this->device_time_s_, this->get_beacon_enabled() ? "on" : "off",
             this->key_check_ >= 0 ? KEY_CHECK[this->key_check_] : "not_read");
  }
  for (uint8_t i = 0; i < SETTING_COUNT; i++) {
    if ((this->pending_ & (1u << i)) != 0 && (this->known_ & (1u << i)) != 0 &&
        this->values_[i] != this->pending_values_[i]) {
      this->session_ok_ = false;
      ESP_LOGW(TAG, "announce: settings: %s is still %u, the device did not take %u", SETTINGS[i].conf,
               (unsigned) this->values_[i], (unsigned) this->pending_values_[i]);
    }
  }
  if (this->session_ok_ && this->has_light_) {
    ESP_LOGI(TAG, "announce: settings: done angle_threshold=%u zigbee=%u dark=%u bright=%u", (unsigned) this->values_[0],
             (unsigned) this->values_[1], (unsigned) this->values_[2], (unsigned) this->values_[3]);
  } else if (this->session_ok_) {
    ESP_LOGI(TAG, "announce: settings: done angle_threshold=%u zigbee=%u", (unsigned) this->values_[0],
             (unsigned) this->values_[1]);
  } else {
    ESP_LOGW(TAG, "announce: settings: incomplete, check the lines above");
  }
}

void ShellyBluDoorWindowZb::on_device_settings_ended_(bool connected) {
  // Called for every way the session ends, in the BLE task (disconnect) or the main loop (nobody woke the device).
  // publish_state() is not thread-safe, so the entities are updated in the main loop. pending_ is left alone here:
  // the next request clears it, and clearing it from two tasks could drop a change that was just made.
  if (connected && this->step_ != Step::DONE)
    ESP_LOGW(TAG, "announce: settings: link lost before the session finished");
  this->step_ = Step::DONE;
  this->defer([this]() {
    this->publish_settings_();
    this->publish_firmware_text_();
  });
}

void ShellyBluDoorWindowZb::publish_settings_() {
  for (uint8_t i = 0; i < SETTING_COUNT; i++) {
    if ((this->known_ & (1u << i)) == 0)
      continue;
    const uint16_t value = this->values_[i];
    if (this->numbers_[i] != nullptr)
      this->numbers_[i]->publish_state(value);
    if (this->switches_[i] != nullptr)
      this->switches_[i]->publish_state(value != 0);
  }
}

void ShellyBluDoorWindowZb::publish_firmware_text_() {
  if (this->firmware_sensor_ == nullptr || this->firmware_text_[0] == 0)
    return;
  // "260530/v1.2.19@613e8a5d" -> "1.2.19", the same form the device-id packet gives.
  const char *v = strstr(this->firmware_text_, "/v");
  v = v != nullptr ? v + 2 : this->firmware_text_;
  char fw[sizeof(this->firmware_text_)];
  snprintf(fw, sizeof(fw), "%.*s", (int) strcspn(v, "@"), v);
  if (this->firmware_sensor_->state != fw)
    this->firmware_sensor_->publish_state(fw);
}

// ==================== Advertisements ====================

void ShellyBluDoorWindowZb::publish_mic_failure_() {
  // While provisioning runs the device may already encrypt with the key we are about to read: a frame that does not
  // verify now is expected, not a wrong key, so it is neither counted nor reported.
  if (this->get_prov_phase_() != ProvPhase::NONE)
    return;
  this->mic_failures_++;
  if (this->mic_failures_sensor_ != nullptr)
    this->mic_failures_sensor_->publish_state(this->mic_failures_);
  if (this->mic_failures_ == 1) {
    ESP_LOGW(TAG, "announce: decrypt_failed reason=mic_mismatch");
    ESP_LOGW(TAG, "hint: encryption_key does not match this device - run provisioning again "
                  "or factory reset the device");
  }
}

void ShellyBluDoorWindowZb::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    this->publish_mic_failure_();
    this->release_gate_on_unreadable_frame_();
    return;
  }
  if (!data.valid)
    return;
  this->mark_alive_();

  const bool config_wait_before = this->is_waiting_for_button_press_();
  const bool prov_wait_before = this->is_waiting_for_prov_press_();
  ShellyBluBtHomeDevice::on_bthome_data(data);
  // A press that confirmed a config or provisioning step is not a user event.
  const bool press_consumed_by_gate = (config_wait_before && !this->is_waiting_for_button_press_()) ||
                                      (prov_wait_before && !this->is_waiting_for_prov_press_());

  // Burst dedupe: the device repeats every frame many times. Gaps and the 0xFF -> 0x00 wrap are normal; the encryption
  // counter restarts after a reboot and cannot be used for this. A frame without a packet id always counts.
  if (data.has_packet_id) {
    if (!bthome_is_new_packet_id(this->has_last_packet_id_, this->last_packet_id_, data.packet_id))
      return;
    this->last_packet_id_ = data.packet_id;
    this->has_last_packet_id_ = true;
  }

  if (data.has_counter && this->counter_sensor_ != nullptr)
    this->counter_sensor_->publish_state(data.counter);

  if (data.has_device_type && data.device_type_id != this->device_type_id_) {
    ESP_LOGW(TAG, "Unexpected device type id 0x%04X (expected 0x%04X)", data.device_type_id, this->device_type_id_);
  }

  if (data.has_firmware && this->firmware_sensor_ != nullptr) {
    char fw[24];
    if (data.firmware_three_part) {
      snprintf(fw, sizeof(fw), "%u.%u.%u", data.firmware[0], data.firmware[1], data.firmware[2]);
    } else {
      snprintf(fw, sizeof(fw), "%u.%u.%u.%u", data.firmware[0], data.firmware[1], data.firmware[2], data.firmware[3]);
    }
    if (this->firmware_sensor_->state != fw)
      this->firmware_sensor_->publish_state(fw);
  }

  // The light level first: an automation on the window then finds the level of the same frame.
  if (data.has_light_level && this->light_level_sensor_ != nullptr) {
    const char *level = light_level_to_str(data.light_level);
    if (level == nullptr) {
      ESP_LOGW(TAG, "Unknown light level %u", data.light_level);
    } else if (this->light_level_sensor_->state != level) {
      this->light_level_sensor_->publish_state(level);
    }
  }

  if (data.has_window) {
    ESP_LOGD(TAG, "Door/Window ZB [%s] %s pid=%u", format_mac(this->get_mac()).c_str(),
             data.window_open ? "open" : "closed", (unsigned) data.packet_id);
    if (this->window_sensor_ != nullptr)
      this->window_sensor_->publish_state(data.window_open);
  }

  if (data.rotation_count > 0 && this->rotation_sensor_ != nullptr && !std::isnan(data.rotation[0]))
    this->rotation_sensor_->publish_state(data.rotation[0]);

  if (!data.has_button_event)
    return;
  if (press_consumed_by_gate) {
    ESP_LOGD(TAG, "button event consumed by press-gated flow");
    return;
  }
  if (data.button_event == EVENT_PRESS) {
    ESP_LOGD(TAG, "Door/Window ZB [%s] button: press", format_mac(this->get_mac()).c_str());
    this->press_cbs_.call();
  } else {
    ESP_LOGW(TAG, "Door/Window ZB [%s] unknown button event 0x%02X", format_mac(this->get_mac()).c_str(), data.button_event);
  }
}

}  // namespace shelly_blu_door_window_zb
}  // namespace esphome
