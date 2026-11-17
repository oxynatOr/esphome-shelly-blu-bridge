#include "shelly_blu_wall_switch_4.h"

#include <cstring>

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_wall_switch_4 {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_btn_ws4";

// cb9e957e-952d-4761-a7e1-4416494a5bfa as NimBLE wants it: the whole 16 bytes reversed. The base class constant
// of the same name is reversed group by group, which read-by-UUID does not match.
static const uint8_t UUID_BEACON_MODE_FULL_LE[16] = {0xfa, 0x5b, 0x4a, 0x49, 0x16, 0x44, 0xe1, 0xa7,
                                                      0x61, 0x47, 0x2d, 0x95, 0x7e, 0x95, 0x9e, 0xcb};

// Watchdog for one info session (connect plus five reads).
static const uint32_t INFO_SESSION_TIMEOUT_MS = 30000;

void ShellyBluWallSwitch4::trigger_device_info_read() {
  if (this->get_config_phase_() != ButtonConfigPhase::NONE || this->get_prov_phase_() != ProvPhase::NONE ||
      this->is_waiting_for_button_press_()) {
    ESP_LOGW(TAG, "device_info: busy, another operation is in progress");
    return;
  }
  this->have_firmware_ = false;
  this->have_bootloader_mac_ = false;
  this->have_device_time_ = false;
  this->beacon_flag_ = -1;
  this->key_check_ = -1;
  this->set_config_phase_(ButtonConfigPhase::DEVICE_SETTINGS);
  // The device is reachable after a press (and at its beacon); the first one connects.
  this->request_config_press_("this wakes the device so it can be read");
}

void ShellyBluWallSwitch4::on_device_settings_connected_() {
  // Runs in the BLE task. Every step starts from the main loop: a GATT callback must not start the next
  // operation itself, the bridge reuses the very callback object that is still executing.
  this->info_step_ = InfoStep::FIRMWARE;
  this->set_timeout("ws4_info_watchdog", INFO_SESSION_TIMEOUT_MS, [this]() {
    if (this->get_config_phase_() != ButtonConfigPhase::DEVICE_SETTINGS)
      return;
    ESP_LOGW(TAG, "device_info: session timed out, disconnecting");
    this->get_bridge()->disconnect();
  });
  this->defer([this]() { this->run_info_step_(); });
}

void ShellyBluWallSwitch4::on_device_settings_ended_(bool connected) {
  this->cancel_timeout("ws4_info_watchdog");
  if (connected && this->info_step_ != InfoStep::DONE)
    ESP_LOGW(TAG, "device_info: link lost before the session finished");
  this->info_step_ = InfoStep::DONE;
}

void ShellyBluWallSwitch4::run_info_step_() {
  if (this->get_config_phase_() != ButtonConfigPhase::DEVICE_SETTINGS)
    return;  // the link is gone already
  switch (this->info_step_) {
    case InfoStep::FIRMWARE:
      this->info_step_ = InfoStep::BOOTLOADER_MAC;
      this->start_info_read_(true, 0x2A26, nullptr, InfoStep::FIRMWARE);
      return;
    case InfoStep::BOOTLOADER_MAC:
      this->info_step_ = InfoStep::KEY;
      this->start_info_read_(true, 0x2A03, nullptr, InfoStep::BOOTLOADER_MAC);
      return;
    case InfoStep::KEY:
      this->info_step_ = InfoStep::TIME;
      this->start_info_read_(false, 0, UUID_ENC_KEY_LE, InfoStep::KEY);
      return;
    case InfoStep::TIME:
      this->info_step_ = InfoStep::BEACON;
      this->start_info_read_(false, 0, UUID_DEVICE_TIME_LE, InfoStep::TIME);
      return;
    case InfoStep::BEACON:
      this->info_step_ = InfoStep::DONE;
      this->start_info_read_(false, 0, UUID_BEACON_MODE_FULL_LE, InfoStep::BEACON);
      return;
    case InfoStep::DONE: {
      static const char *const KEY_CHECK[] = {"differs_from_stored", "matches_stored", "no_stored_key", "all_zero"};
      const char *key_text = (this->key_check_ >= 0 && this->key_check_ <= 3) ? KEY_CHECK[this->key_check_] : "not_read";
      ESP_LOGI(TAG, "announce: device_info: firmware=%s bootloader_mac=%s device_time_s=%u beacon=%d key_on_device=%s",
               this->have_firmware_ ? this->firmware_text_ : "?",
               this->have_bootloader_mac_ ? format_mac(this->bootloader_mac_).c_str() : "?",
               (unsigned) (this->have_device_time_ ? this->device_time_s_ : 0), this->beacon_flag_, key_text);
      this->get_bridge()->disconnect();
      return;
    }
  }
}

void ShellyBluWallSwitch4::start_info_read_(bool uuid16, uint16_t uuid16_value, const uint8_t *uuid128_le,
                                             InfoStep which) {
  auto cb = [this, which](bool ok, const uint8_t *data, uint16_t len) {
    if (!ok || data == nullptr) {
      ESP_LOGW(TAG, "announce: device_info: read_failed step=%d", (int) which);
    } else {
      switch (which) {
        case InfoStep::FIRMWARE: {
          const uint16_t max_len = (uint16_t) (sizeof(this->firmware_text_) - 1);
          const uint16_t n = len < max_len ? len : max_len;
          memcpy(this->firmware_text_, data, n);
          this->firmware_text_[n] = 0;
          this->have_firmware_ = true;
          break;
        }
        case InfoStep::BOOTLOADER_MAC:
          if (len >= 6) {
            memcpy(this->bootloader_mac_, data, 6);
            this->have_bootloader_mac_ = true;
          }
          break;
        case InfoStep::KEY:
          if (len == 16) {
            bool all_zero = true;
            for (uint8_t i = 0; i < 16; i++)
              all_zero = all_zero && data[i] == 0;
            const uint8_t *stored = this->get_encryption_key();
            // The key itself is never printed; only whether it is the one we hold.
            this->key_check_ = all_zero ? 3 : (stored == nullptr ? 2 : (memcmp(stored, data, 16) == 0 ? 1 : 0));
          }
          break;
        case InfoStep::TIME:
          if (len >= 4) {
            this->device_time_s_ = (uint32_t) data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) |
                                   ((uint32_t) data[3] << 24);
            this->have_device_time_ = true;
          }
          break;
        case InfoStep::BEACON:
          if (len >= 1)
            this->beacon_flag_ = data[0];
          break;
        default:
          break;
      }
    }
    this->defer([this]() { this->run_info_step_(); });
  };
  if (uuid16)
    this->get_bridge()->gatt_read_uuid16(uuid16_value, std::move(cb));
  else
    this->get_bridge()->gatt_read_uuid128(uuid128_le, std::move(cb));
}

void ShellyBluWallSwitch4::announce_provisioning_instructions_() {
  this->announce_action_("PUT THE WALL SWITCH INTO PAIRING MODE NOW", "PRESS A BUTTON 4 TIMES",
                         "press any button 4 times, or hold two buttons together for ~10 s",
                         "the LED blinks once every 2 s; the bridge notices by itself and carries on",
                         shelly_blu_bridge::PROV_PAIRING_MODE_TIMEOUT_MS, /*step=*/1);
}

int ShellyBluWallSwitch4::event_index_(uint8_t event_code) {
  switch (event_code) {
    case 0x01:
      return 0;
    case 0x02:
      return 1;
    case 0x03:
      return 2;
    case 0x04:
      return 3;
    case 0x80:
      return 4;
    case 0x05:
      return 5;
    case 0x06:
      return 6;
    default:
      return -1;
  }
}

const char *ShellyBluWallSwitch4::event_to_str_(uint8_t event_code) {
  switch (event_code) {
    case 0x01:
      return "press";
    case 0x02:
      return "double_press";
    case 0x03:
      return "triple_press";
    case 0x04:
      return "long_press";
    case 0x80:
      return "hold";
    case 0x05:
      return "long_double_press";
    case 0x06:
      return "long_triple_press";
    default:
      return "unknown";
  }
}

void ShellyBluWallSwitch4::add_on_button_event_callback(uint8_t button_index, uint8_t event_code,
                                                         std::function<void()> &&cb) {
  if (button_index >= BUTTON_COUNT)
    return;
  const int idx = event_index_(event_code);
  if (idx < 0)
    return;
  this->event_cbs_[button_index][idx].add(std::move(cb));
}

void ShellyBluWallSwitch4::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    ShellyBluButton::on_bthome_data(data);  // reports the wrong key once
    return;
  }
  if (!data.valid)
    return;

  const bool read_wait_before = this->is_waiting_for_button_press_();

  ShellyBluButton::on_bthome_data(data);

  // A press that the base consumed as the confirmation of a press-gated step is not a user event.
  const bool press_consumed_by_gate = read_wait_before && !this->is_waiting_for_button_press_();

  if (!bthome_is_new_packet_id(this->has_last_packet_id_ws_, this->last_packet_id_ws_, data.packet_id))
    return;
  this->last_packet_id_ws_ = data.packet_id;
  this->has_last_packet_id_ws_ = true;

  const uint8_t event_count = data.button_event_count > BtHomeData::MAX_BUTTON_EVENTS
                                  ? BtHomeData::MAX_BUTTON_EVENTS
                                  : data.button_event_count;

  for (uint8_t i = 0; i < event_count && i < BUTTON_COUNT; i++) {
    const uint8_t ev = data.button_events[i];
    if (ev == 0x00)
      continue;

    if (press_consumed_by_gate && ev == static_cast<uint8_t>(ButtonEvent::PRESS))
      continue;

    if (i == 0 && ev == static_cast<uint8_t>(ButtonEvent::PRESS)) {
      if (this->get_config_phase_() == ButtonConfigPhase::READ_DEVICE_INFO ||
          this->get_prov_phase_() != ProvPhase::NONE) {
        ESP_LOGD(TAG, "button_1 press consumed by press-gated flow");
        continue;
      }
    }

    const int idx = event_index_(ev);
    if (idx < 0) {
      ESP_LOGW(TAG, "Unknown event for button_%u: 0x%02X", i + 1, ev);
      continue;
    }

    // pid and ctr (the encryption counter, plain frames have none) both restart after a reboot of the device,
    // so a jump back to a small value in this line shows that it restarted.
    ESP_LOGD(TAG, "Button [%s] button_%u event: %s (0x%02X) pid=%u ctr=%d", format_mac(this->get_mac()).c_str(),
             i + 1, event_to_str_(ev), ev, (unsigned) data.packet_id, data.has_counter ? (int) data.counter : -1);

    this->event_cbs_[i][idx].call();
  }
}

}  // namespace shelly_blu_wall_switch_4
}  // namespace esphome
