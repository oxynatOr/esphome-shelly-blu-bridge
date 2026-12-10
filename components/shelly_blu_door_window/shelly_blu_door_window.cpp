#include "shelly_blu_door_window.h"

#include <cmath>
#include <cstdio>

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_door_window {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_dw";

void ShellyBluDoorWindow::setup() {
  ShellyBluBtHomeDevice::setup();
  // The counter is only published when a frame fails verification, which a correct key never causes.
  // Without a first value Home Assistant shows "unknown" for as long as everything is fine.
  if (mic_failures_sensor_ != nullptr)
    mic_failures_sensor_->publish_state(mic_failures_);
}

void ShellyBluDoorWindow::add_on_button_event_callback(uint8_t event_code,
                                                      std::function<void()> &&cb) {
  if (bthome_is_hold_event(event_code)) {
    hold_cbs_.add(std::move(cb));
  } else if (event_code == EVENT_PRESS) {
    press_cbs_.add(std::move(cb));
  }
}

void ShellyBluDoorWindow::announce_provisioning_instructions_() {
  ESP_LOGD(TAG, "prov: requested passkey=%u", (unsigned) this->get_passkey_());
  // Two separate presses on this model, and getting them the wrong way round is the
  // mistake that cost several runs: the hold comes first and puts the device into pairing
  // mode, the short press comes later and makes it accept the passkey.
  this->announce_action_("HOLD THE BUTTON ON THE DEVICE NOW", "HOLD THE BUTTON",
                         "hold it ~10s, until the device enters pairing mode",
                         "the bridge notices by itself — one more short press comes later",
                         shelly_blu_bridge::PROV_PAIRING_MODE_TIMEOUT_MS, /*step=*/1);
}

void ShellyBluDoorWindow::publish_mic_failure_() {
  // While provisioning runs the device may already encrypt with the key we are about to read: a frame that does
  // not verify now is expected, not a wrong key, so it is neither counted nor reported.
  if (this->get_prov_phase_() != ProvPhase::NONE)
    return;
  mic_failures_++;
  if (mic_failures_sensor_ != nullptr)
    mic_failures_sensor_->publish_state(mic_failures_);
  if (mic_failures_ == 1) {
    ESP_LOGW(TAG, "announce: decrypt_failed reason=mic_mismatch");
    ESP_LOGW(TAG, "hint: encryption_key does not match this device — pair it again with its provisioning "
                  "button (the device then reads its key out), or remove encryption_key from the YAML");
  }
}

void ShellyBluDoorWindow::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    publish_mic_failure_();
    this->release_gate_on_unreadable_frame_();
    return;
  }
  if (!data.valid)
    return;

  // Base handles the battery sensor, the provisioning/config press gates and its own
  // callbacks.
  const bool read_wait_before = this->is_waiting_for_button_press_();
  const bool prov_wait_before = this->is_waiting_for_prov_press_();
  ShellyBluBtHomeDevice::on_bthome_data(data);
  // A press that confirmed a config or provisioning step is not a user event.
  const bool press_consumed_by_gate =
      (read_wait_before && !this->is_waiting_for_button_press_()) ||
      (prov_wait_before && !this->is_waiting_for_prov_press_());

  // Burst dedupe. Gaps and the 0xFF -> 0x00 wrap are normal; the encryption counter is
  // NOT usable here because it restarts at 0 after every reboot (SPEC section 6).
  // A frame without a packet id cannot be told from a repeat, so it always counts.
  if (data.has_packet_id) {
    if (!bthome_is_new_packet_id(has_last_packet_id_, last_packet_id_dw_, data.packet_id))
      return;
    last_packet_id_dw_ = data.packet_id;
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
    snprintf(fw, sizeof(fw), "%u.%u.%u.%u", data.firmware[0], data.firmware[1],
             data.firmware[2], data.firmware[3]);
    if (firmware_sensor_->state != fw)
      firmware_sensor_->publish_state(fw);
  }

  if (data.has_window && window_sensor_ != nullptr)
    window_sensor_->publish_state(data.window_open);

  if (!std::isnan(data.illuminance) && illuminance_sensor_ != nullptr)
    illuminance_sensor_->publish_state(data.illuminance);

  if (data.rotation_count > 0 && rotation_sensor_ != nullptr && !std::isnan(data.rotation[0]))
    rotation_sensor_->publish_state(data.rotation[0]);

  if (!data.has_button_event)
    return;

  // The gate accepts any button event, so suppress hold as well, not just press.
  if (press_consumed_by_gate) {
    ESP_LOGD(TAG, "button event consumed by press-gated flow");
    return;
  }

  const uint8_t ev = data.button_event;
  const uint8_t *m = this->get_mac();
  if (bthome_is_hold_event(ev)) {
    ESP_LOGD(TAG, "Door/Window [%s] button: hold (0x%02X)", format_mac(m).c_str(), ev);
    hold_cbs_.call();
  } else if (ev == EVENT_PRESS) {
    ESP_LOGD(TAG, "Door/Window [%s] button: press (0x%02X)", format_mac(m).c_str(), ev);
    press_cbs_.call();
  } else {
    ESP_LOGW(TAG, "Door/Window [%s] unknown button event 0x%02X", format_mac(m).c_str(), ev);
  }
}

}  // namespace shelly_blu_door_window
}  // namespace esphome
