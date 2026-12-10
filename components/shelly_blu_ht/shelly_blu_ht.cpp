#include "shelly_blu_ht.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_ht {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_ht";

// 0de178e5-a95d-4988-b042-7145d540a000 / ...a002 (little-endian)
const uint8_t ShellyBluHt::UUID_TEMPERATURE_OFFSET_LE[16] = {
  0x00, 0xa0, 0x40, 0xd5, 0x45, 0x71, 0x42, 0xb0, 0x88, 0x49, 0x5d, 0xa9, 0xe5, 0x78, 0xe1, 0x0d};
const uint8_t ShellyBluHt::UUID_HUMIDITY_OFFSET_LE[16] = {
  0x02, 0xa0, 0x40, 0xd5, 0x45, 0x71, 0x42, 0xb0, 0x88, 0x49, 0x5d, 0xa9, 0xe5, 0x78, 0xe1, 0x0d};

// Watchdog for one settings session (connect, up to two writes, two reads).
static const uint32_t SETTINGS_SESSION_TIMEOUT_MS = 30000;

// 68348d04-f62c-435d-b075-cc54b9f049cc (little-endian): one byte, 0x01 after provisioning. Meaning not documented.
const uint8_t ShellyBluHt::UUID_MODE_FLAG_LE[16] = {
  0xcc, 0x49, 0xf0, 0xb9, 0x54, 0xcc, 0x75, 0xb0, 0x5d, 0x43, 0x2c, 0xf6, 0x04, 0x8d, 0x34, 0x68};

void ShellyBluHt::setup() {
  ShellyBluBtHomeDevice::setup();
  // Only published on a failed verification, which a correct key never causes. Without a first
  // value Home Assistant shows "unknown" for as long as everything is fine.
  if (mic_failures_sensor_ != nullptr)
    mic_failures_sensor_->publish_state(mic_failures_);
  // Counts from boot: a device that never shows up is stale after the same time as one that went quiet.
  this->last_frame_ms_ = millis();
  if (this->stale_timeout_ms_ > 0)
    this->set_interval("ht_stale_check", 10000, [this]() { this->check_stale_(); });
}

void ShellyBluHt::mark_alive_() {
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

void ShellyBluHt::check_stale_() {
  if (this->stale_timeout_ms_ == 0 || this->stale_)
    return;
  const uint32_t silent_ms = millis() - this->last_frame_ms_;
  if (silent_ms < this->stale_timeout_ms_)
    return;
  this->stale_ = true;
  ESP_LOGW(TAG, "announce: stale: no advertisement for %u s, publishing the measurements as unknown",
           (unsigned) (silent_ms / 1000));
  if (this->temperature_sensor_ != nullptr)
    this->temperature_sensor_->publish_state(NAN);
  if (this->humidity_sensor_ != nullptr)
    this->humidity_sensor_->publish_state(NAN);
  if (this->battery_sensor_out_ != nullptr)
    this->battery_sensor_out_->publish_state(NAN);
  if (this->connectivity_sensor_ != nullptr)
    this->connectivity_sensor_->publish_state(false);
}

void ShellyBluHt::add_on_button_event_callback(uint8_t event_code, std::function<void()> &&cb) {
  if (bthome_is_hold_event(event_code)) {
    hold_cbs_.add(std::move(cb));
  } else if (event_code == EVENT_PRESS) {
    press_cbs_.add(std::move(cb));
  }
}

void ShellyBluHt::announce_provisioning_instructions_() {
  ESP_LOGD(TAG, "prov: requested passkey=%u", (unsigned) this->get_passkey_());
  this->announce_action_("PUT THE H&T INTO PAIRING MODE NOW", "PRESS THE BUTTON 4 TIMES",
                         "press the button 4 times, or hold it for 10 s",
                         "the LED blinks once every 2 s; the bridge notices by itself and carries on",
                         shelly_blu_bridge::PROV_PAIRING_MODE_TIMEOUT_MS, /*step=*/1);
}

// ==================== Offsets ====================

void ShellyBluHt::set_temperature_offset(float celsius) {
  if (!(std::fabs(celsius) <= TEMPERATURE_OFFSET_LIMIT)) {
    ESP_LOGW(TAG, "offsets: temperature offset %.1f out of range (+-%.0f degC)", celsius, TEMPERATURE_OFFSET_LIMIT);
    this->publish_offsets_();
    return;
  }
  this->begin_settings_(true, (int16_t) lroundf(celsius * 10.0f), false, 0, false,
                        "this confirms the temperature offset change");
}

void ShellyBluHt::set_humidity_offset(float percent) {
  if (!(std::fabs(percent) <= HUMIDITY_OFFSET_LIMIT)) {
    ESP_LOGW(TAG, "offsets: humidity offset %.0f out of range (+-%.0f %%)", percent, HUMIDITY_OFFSET_LIMIT);
    this->publish_offsets_();
    return;
  }
  this->begin_settings_(false, 0, true, (int16_t) lroundf(percent), false,
                        "this confirms the humidity offset change");
}

void ShellyBluHt::read_offsets() {
  this->begin_settings_(false, 0, false, 0, false, "this wakes the device so its offsets can be read");
}

void ShellyBluHt::read_info() {
  this->begin_settings_(false, 0, false, 0, true, "this wakes the device so it can be read");
}

void ShellyBluHt::begin_settings_(bool write_temperature, int16_t temperature_raw, bool write_humidity,
                                  int16_t humidity_raw, bool read_info, const char *what_for) {
  if (this->get_config_phase_() != ButtonConfigPhase::NONE || this->get_prov_phase_() != ProvPhase::NONE ||
      this->is_waiting_for_button_press_()) {
    ESP_LOGW(TAG, "offsets: busy, another operation is in progress");
    this->publish_offsets_();
    return;
  }
  this->write_temperature_ = write_temperature;
  this->write_humidity_ = write_humidity;
  this->temperature_raw_ = temperature_raw;
  this->humidity_raw_ = humidity_raw;
  this->read_info_ = read_info;
  ESP_LOGD(TAG, "offsets: requested write_temperature=%d (%d) write_humidity=%d (%d)", (int) write_temperature,
           (int) temperature_raw, (int) write_humidity, (int) humidity_raw);
  this->begin_device_settings_();
  // The device is reachable after a press and at each 60 s beacon; whichever comes first connects.
  this->request_config_press_(what_for);
}

void ShellyBluHt::on_device_settings_connected_() {
  // Runs in the BLE task. Each step starts from the main loop: a GATT callback must not start the next
  // operation itself, the bridge reuses the very callback object that is still executing.
  this->settings_ok_ = true;
  this->settings_step_ = SettingsStep::WRITE_TEMPERATURE;
  this->set_timeout("ht_settings_watchdog", SETTINGS_SESSION_TIMEOUT_MS, [this]() {
    if (this->get_config_phase_() != ButtonConfigPhase::DEVICE_SETTINGS)
      return;
    ESP_LOGW(TAG, "offsets: session timed out, disconnecting");
    this->settings_ok_ = false;
    this->get_bridge()->disconnect();
  });
  this->defer([this]() { this->run_settings_step_(); });
}

void ShellyBluHt::run_settings_step_() {
  if (this->get_config_phase_() != ButtonConfigPhase::DEVICE_SETTINGS)
    return;  // the link is gone already
  for (;;) {
    switch (this->settings_step_) {
      case SettingsStep::WRITE_TEMPERATURE:
        this->settings_step_ = SettingsStep::WRITE_HUMIDITY;
        if (this->write_temperature_) {
          this->write_offset_(UUID_TEMPERATURE_OFFSET_LE, this->temperature_raw_, "temperature");
          return;
        }
        break;
      case SettingsStep::WRITE_HUMIDITY:
        this->settings_step_ = SettingsStep::READ_FIRMWARE;
        if (this->write_humidity_) {
          this->write_offset_(UUID_HUMIDITY_OFFSET_LE, this->humidity_raw_, "humidity");
          return;
        }
        break;
      case SettingsStep::READ_FIRMWARE:
        this->settings_step_ = SettingsStep::READ_BOOTLOADER_MAC;
        if (this->read_info_) {
          this->start_info_read_(true, 0x2A26, nullptr, SettingsStep::READ_FIRMWARE);
          return;
        }
        break;
      case SettingsStep::READ_BOOTLOADER_MAC:
        this->settings_step_ = SettingsStep::READ_KEY;
        if (this->read_info_) {
          this->start_info_read_(true, 0x2A03, nullptr, SettingsStep::READ_BOOTLOADER_MAC);
          return;
        }
        break;
      case SettingsStep::READ_KEY:
        this->settings_step_ = SettingsStep::READ_TIME;
        if (this->read_info_) {
          this->start_info_read_(false, 0, UUID_ENC_KEY_LE, SettingsStep::READ_KEY);
          return;
        }
        break;
      case SettingsStep::READ_TIME:
        this->settings_step_ = SettingsStep::READ_MODE_FLAG;
        if (this->read_info_) {
          this->start_info_read_(false, 0, UUID_DEVICE_TIME_LE, SettingsStep::READ_TIME);
          return;
        }
        break;
      case SettingsStep::READ_MODE_FLAG:
        this->settings_step_ = SettingsStep::READ_TEMPERATURE;
        if (this->read_info_) {
          this->start_info_read_(false, 0, UUID_MODE_FLAG_LE, SettingsStep::READ_MODE_FLAG);
          return;
        }
        break;
      case SettingsStep::READ_TEMPERATURE:
        this->settings_step_ = SettingsStep::READ_HUMIDITY;
        this->read_offset_(UUID_TEMPERATURE_OFFSET_LE, false);
        return;
      case SettingsStep::READ_HUMIDITY:
        this->settings_step_ = SettingsStep::DONE;
        this->read_offset_(UUID_HUMIDITY_OFFSET_LE, true);
        return;
      case SettingsStep::DONE:
        if (this->read_info_) {
          static const char *const KEY_CHECK[] = {"differs_from_stored", "matches_stored", "no_stored_key", "all_zero"};
          const char *key_text =
              (this->key_check_ >= 0 && this->key_check_ <= 3) ? KEY_CHECK[this->key_check_] : "not_read";
          ESP_LOGI(TAG,
                   "announce: device_info: firmware=%s bootloader_mac=%s device_time_s=%u mode_flag=%d key_on_device=%s",
                   this->have_firmware_ ? this->firmware_text_ : "?",
                   this->have_bootloader_mac_ ? format_mac(this->bootloader_mac_).c_str() : "?",
                   (unsigned) (this->have_device_time_ ? this->device_time_s_ : 0), this->mode_flag_, key_text);
        }
        if (this->settings_ok_) {
          ESP_LOGI(TAG, "announce: offsets: done temperature=%.1f humidity=%.0f", this->temperature_offset_,
                   this->humidity_offset_);
        } else {
          ESP_LOGW(TAG, "announce: offsets: incomplete, check the lines above");
        }
        this->get_bridge()->disconnect();
        return;
    }
  }
}

void ShellyBluHt::start_info_read_(bool uuid16, uint16_t uuid16_value, const uint8_t *uuid128_le, SettingsStep which) {
  auto cb = [this, which](bool ok, const uint8_t *data, uint16_t len) {
    if (!ok || data == nullptr) {
      this->settings_ok_ = false;
      ESP_LOGW(TAG, "announce: device_info: read_failed step=%d", (int) which);
    } else {
      switch (which) {
        case SettingsStep::READ_FIRMWARE: {
          const uint16_t max_len = (uint16_t) (sizeof(this->firmware_text_) - 1);
          const uint16_t n = len < max_len ? len : max_len;
          memcpy(this->firmware_text_, data, n);
          this->firmware_text_[n] = 0;
          this->have_firmware_ = true;
          break;
        }
        case SettingsStep::READ_BOOTLOADER_MAC:
          if (len >= 6) {
            memcpy(this->bootloader_mac_, data, 6);
            this->have_bootloader_mac_ = true;
          }
          break;
        case SettingsStep::READ_KEY:
          if (len == 16) {
            bool all_zero = true;
            for (uint8_t i = 0; i < 16; i++)
              all_zero = all_zero && data[i] == 0;
            const uint8_t *stored = this->get_encryption_key();
            // The key itself is never printed; only whether it is the one we hold.
            this->key_check_ = all_zero ? 3 : (stored == nullptr ? 2 : (memcmp(stored, data, 16) == 0 ? 1 : 0));
          }
          break;
        case SettingsStep::READ_TIME:
          if (len >= 4) {
            this->device_time_s_ = (uint32_t) data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) |
                                   ((uint32_t) data[3] << 24);
            this->have_device_time_ = true;
          }
          break;
        case SettingsStep::READ_MODE_FLAG:
          if (len >= 1)
            this->mode_flag_ = data[0];
          break;
        default:
          break;
      }
    }
    this->defer([this]() { this->run_settings_step_(); });
  };
  if (uuid16)
    this->get_bridge()->gatt_read_uuid16(uuid16_value, std::move(cb));
  else
    this->get_bridge()->gatt_read_uuid128(uuid128_le, std::move(cb));
}

void ShellyBluHt::write_offset_(const uint8_t *uuid_le, int16_t raw, const char *name) {
  const uint8_t data[2] = {(uint8_t) (raw & 0xFF), (uint8_t) ((raw >> 8) & 0xFF)};
  ESP_LOGD(TAG, "offsets: write %s raw=%d", name, (int) raw);
  this->get_bridge()->gatt_write_char(uuid_le, data, 2, [this, name](bool ok) {
    if (!ok) {
      this->settings_ok_ = false;
      ESP_LOGE(TAG, "announce: offsets: failed reason=%s_write_rejected", name);
    }
    this->defer([this]() { this->run_settings_step_(); });
  });
}

void ShellyBluHt::read_offset_(const uint8_t *uuid_le, bool humidity) {
  this->get_bridge()->gatt_read_char(uuid_le, [this, humidity](bool ok, const uint8_t *data, uint16_t len) {
    if (ok && data != nullptr && len >= 2) {
      const int16_t raw = (int16_t) ((uint16_t) data[0] | ((uint16_t) data[1] << 8));
      if (humidity) {
        this->humidity_offset_ = (float) raw;
        this->have_humidity_offset_ = true;
      } else {
        this->temperature_offset_ = (float) raw * 0.1f;
        this->have_temperature_offset_ = true;
      }
    } else {
      this->settings_ok_ = false;
      ESP_LOGE(TAG, "announce: offsets: failed reason=%s_read_failed", humidity ? "humidity" : "temperature");
    }
    this->defer([this]() { this->run_settings_step_(); });
  });
}

void ShellyBluHt::on_device_settings_ended_(bool connected) {
  // Called for every way the session ends, in the BLE task (disconnect) or the main loop (press wait
  // timed out). Hand the entity update to the main loop: publish_state() is not thread-safe.
  this->cancel_timeout("ht_settings_watchdog");
  if (connected && this->settings_step_ != SettingsStep::DONE)
    ESP_LOGW(TAG, "announce: offsets: link lost before the session finished");
  this->write_temperature_ = false;
  this->write_humidity_ = false;
  this->settings_step_ = SettingsStep::DONE;
  this->defer([this]() {
    this->publish_offsets_();
    this->publish_info_();
  });
}

void ShellyBluHt::publish_info_() {
  if (this->firmware_sensor_ == nullptr || !this->have_firmware_)
    return;
  // "260306/v1.2.12@9dc1b933" -> "1.2.12", the same form the device-id packet gives.
  char fw[24] = {};
  const char *v = strstr(this->firmware_text_, "/v");
  if (v != nullptr) {
    v += 2;
    size_t n = 0;
    while (v[n] != 0 && v[n] != '@' && n < sizeof(fw) - 1)
      n++;
    memcpy(fw, v, n);
  } else {
    // Cut to the buffer on purpose (a plain "%s" made the compiler warn about truncation).
    snprintf(fw, sizeof(fw), "%.*s", (int) (sizeof(fw) - 1), this->firmware_text_);
  }
  if (this->firmware_sensor_->state != fw)
    this->firmware_sensor_->publish_state(fw);
}

void ShellyBluHt::publish_offsets_() {
  if (this->temperature_offset_number_ != nullptr && this->have_temperature_offset_)
    this->temperature_offset_number_->publish_state(this->temperature_offset_);
  if (this->humidity_offset_number_ != nullptr && this->have_humidity_offset_)
    this->humidity_offset_number_->publish_state(this->humidity_offset_);
}

void ShellyBluHt::publish_mic_failure_() {
  // While provisioning runs the device may already encrypt with the key we are about to read: a frame that does
  // not verify now is expected, not a wrong key, so it is neither counted nor reported.
  if (this->get_prov_phase_() != ProvPhase::NONE)
    return;
  mic_failures_++;
  if (mic_failures_sensor_ != nullptr)
    mic_failures_sensor_->publish_state(mic_failures_);
  if (mic_failures_ == 1) {
    ESP_LOGW(TAG, "announce: decrypt_failed reason=mic_mismatch");
    ESP_LOGW(TAG, "hint: encryption_key does not match this device - run provisioning again "
                  "or factory reset the device");
  }
}

void ShellyBluHt::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    publish_mic_failure_();
    this->release_gate_on_unreadable_frame_();
    return;
  }
  if (!data.valid)
    return;
  this->mark_alive_();

  const bool read_wait_before = this->is_waiting_for_button_press_();
  const bool prov_wait_before = this->is_waiting_for_prov_press_();
  ShellyBluBtHomeDevice::on_bthome_data(data);
  // A press that confirmed a config or provisioning step is not a user event.
  const bool press_consumed_by_gate =
      (read_wait_before && !this->is_waiting_for_button_press_()) ||
      (prov_wait_before && !this->is_waiting_for_prov_press_());

  // Burst dedupe: the device repeats every frame many times. Gaps and the 0xFF -> 0x00 wrap are
  // normal; the encryption counter restarts after a reboot and cannot be used for this.
  // A frame without a packet id cannot be told from a repeat, so it always counts.
  if (data.has_packet_id) {
    if (!bthome_is_new_packet_id(has_last_packet_id_, last_packet_id_ht_, data.packet_id))
      return;
    last_packet_id_ht_ = data.packet_id;
    has_last_packet_id_ = true;
  }

  if (data.has_counter && counter_sensor_ != nullptr)
    counter_sensor_->publish_state(data.counter);

  if (data.has_device_type && data.device_type_id != DEVICE_TYPE_ID) {
    ESP_LOGW(TAG, "Unexpected device type id 0x%04X (expected 0x%04X)", data.device_type_id,
             DEVICE_TYPE_ID);
  }

  if (data.has_firmware && firmware_sensor_ != nullptr) {
    char fw[24];
    if (data.firmware_three_part) {
      snprintf(fw, sizeof(fw), "%u.%u.%u", data.firmware[0], data.firmware[1], data.firmware[2]);
    } else {
      snprintf(fw, sizeof(fw), "%u.%u.%u.%u", data.firmware[0], data.firmware[1], data.firmware[2],
               data.firmware[3]);
    }
    if (firmware_sensor_->state != fw)
      firmware_sensor_->publish_state(fw);
  }

  if (!std::isnan(data.temperature) && temperature_sensor_ != nullptr)
    temperature_sensor_->publish_state(data.temperature);

  if (!std::isnan(data.humidity) && humidity_sensor_ != nullptr)
    humidity_sensor_->publish_state(data.humidity);

  if (!data.has_button_event)
    return;

  if (press_consumed_by_gate) {
    ESP_LOGD(TAG, "button event consumed by press-gated flow");
    return;
  }

  const uint8_t ev = data.button_event;
  const uint8_t *m = this->get_mac();
  if (bthome_is_hold_event(ev)) {
    ESP_LOGD(TAG, "H&T [%s] button: hold (0x%02X)", format_mac(m).c_str(), ev);
    hold_cbs_.call();
  } else if (ev == EVENT_PRESS) {
    ESP_LOGD(TAG, "H&T [%s] button: press (0x%02X)", format_mac(m).c_str(), ev);
    press_cbs_.call();
  } else {
    ESP_LOGW(TAG, "H&T [%s] unknown button event 0x%02X", format_mac(m).c_str(), ev);
  }
}

}  // namespace shelly_blu_ht
}  // namespace esphome
