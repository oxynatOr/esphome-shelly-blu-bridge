#include "shelly_blu_remote_control_zb.h"

#include <cmath>

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/button_event_table.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_remote_control_zb {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_rc_zb";

static const shelly_blu_bridge::ButtonEventSlot EVENT_SLOTS[] = {
  {0x01, "press"},
  {0x80, "hold"},
};

int ShellyBluRemoteControlZb::event_index_(uint8_t event_code) {
  return shelly_blu_bridge::button_event_slot(EVENT_SLOTS, event_code);
}

const char *ShellyBluRemoteControlZb::event_to_str_(uint8_t event_code) {
  return shelly_blu_bridge::button_event_name(EVENT_SLOTS, event_code);
}

void ShellyBluRemoteControlZb::add_on_button_event_callback(uint8_t button_index, uint8_t event_code,
                                                            std::function<void()> &&cb) {
  if (button_index >= BUTTON_COUNT)
    return;
  int idx = event_index_(event_code);
  if (idx < 0)
    return;
  event_cbs_[button_index][idx].add(std::move(cb));
}

void ShellyBluRemoteControlZb::trigger_device_info_read() {
  ESP_LOGW(TAG, "announce: device_info: not supported reason=model_layout");
  ESP_LOGW(TAG, "hint: the Remote Control ZB has no device info this bridge can read (its characteristics differ from "
                "the Button1 family); its events need no setup");
}

void ShellyBluRemoteControlZb::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    ShellyBluBtHomeDevice::on_bthome_data(data);  // reports the wrong key once
    return;
  }
  if (!data.valid)
    return;

  const bool read_wait_before = this->is_waiting_for_button_press_();

  // Base handles battery publish + its own (button-1) callbacks.
  ShellyBluBtHomeDevice::on_bthome_data(data);

  const bool press_consumed_by_gate = read_wait_before && !this->is_waiting_for_button_press_();

  // A frame without a packet id (object 0x00) cannot be told from a repeat, so it is never dropped.
  if (data.has_packet_id) {
    if (!bthome_is_new_packet_id(has_last_packet_id_rc_, last_packet_id_rc_, data.packet_id))
      return;
    last_packet_id_rc_ = data.packet_id;
    has_last_packet_id_rc_ = true;
  }

  // Active channel (0x60)
  if (data.has_channel && active_channel_sensor_ != nullptr)
    active_channel_sensor_->publish_state(data.active_channel);

  // Rotation / magic wand (0x3F, up to 3 axes)
  const uint8_t rot = data.rotation_count > BtHomeData::MAX_ROTATION ? BtHomeData::MAX_ROTATION : data.rotation_count;
  for (uint8_t a = 0; a < rot && a < MAX_ROTATION_AXES; a++) {
    if (rotation_sensor_[a] != nullptr && !std::isnan(data.rotation[a]))
      rotation_sensor_[a]->publish_state(data.rotation[a]);
  }

  // Scroll wheel (0x3C): direction 1=left/CCW, 2=right/CW; steps 0..127.
  if (data.has_dimmer && data.dimmer_direction != 0) {
    int steps = static_cast<int>(data.dimmer_steps);
    if (data.dimmer_direction == 1)
      steps = -steps;  // left/CCW negative
    const uint8_t *m = this->get_mac();
    ESP_LOGD(TAG, "Wheel [%s] dir=%s steps=%d", format_mac(m).c_str(),
             data.dimmer_direction == 1 ? "left" : "right", static_cast<int>(data.dimmer_steps));
    wheel_cb_.call(steps);
  }

  // Buttons (0x3A, 2 objects by position)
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

    int idx = event_index_(ev);
    if (idx < 0) {
      ESP_LOGW(TAG, "Unknown event for button_%u: 0x%02X", i + 1, ev);
      continue;
    }

    const uint8_t *m = this->get_mac();
    ESP_LOGD(TAG, "Button [%s] button_%u event: %s (0x%02X)", format_mac(m).c_str(), i + 1, event_to_str_(ev), ev);

    event_cbs_[i][idx].call();
  }
}

}  // namespace shelly_blu_remote_control_zb
}  // namespace esphome
