#include "shelly_blu_rc_button_4.h"

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/shelly_blu_button_events.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_rc_button_4 {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_btn_rc4";

// Slot order is the order of the callback table. 
// On this model 0xFE is a release event and has its own YAML key (on_button_N_release). On the
// other models 0xFE is the hold of firmware older than 1.0.20 (ShellyBluButton::ButtonEvent::HOLD_LEGACY).
// Unverified against an RC Button 4 capture; do not unify the two meanings without one.
// Slot order is the order of the callback table. 0xFE is a release event on this model and has its own
// YAML key (on_button_N_release); on the other models 0xFE is the hold of firmware older than 1.0.20
// (ShellyBluButton::ButtonEvent::HOLD_LEGACY). Unverified against an RC Button 4 capture; do not unify
// the two meanings without one.
static const shelly_blu_bridge::ButtonEventSlot EVENT_SLOTS[] = {
  {0x01, "press"},
  {0x02, "double_press"},
  {0x03, "triple_press"},
  {0x04, "long_press"},
  {0x80, "hold"},
  {0xFE, "release"},
  {0x05, "long_double_press"},
  {0x06, "long_triple_press"},
};

int ShellyBluRcButton4::event_index_(uint8_t event_code) {
  return shelly_blu_bridge::button_event_slot(EVENT_SLOTS, event_code);
}

const char *ShellyBluRcButton4::event_to_str_(uint8_t event_code) {
  return shelly_blu_bridge::button_event_name(EVENT_SLOTS, event_code);
}

void ShellyBluRcButton4::add_on_button_event_callback(uint8_t button_index, uint8_t event_code,
                                                       std::function<void()> &&cb) {
  if (button_index >= BUTTON_COUNT)
    return;
  int idx = event_index_(event_code);
  if (idx < 0)
    return;
  event_cbs_[button_index][idx].add(std::move(cb));
}

void ShellyBluRcButton4::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    ShellyBluButton::on_bthome_data(data);  // reports the wrong key once
    return;
  }
  if (!data.valid)
    return;

  const bool read_wait_before = this->is_waiting_for_button_press_();
  const bool prov_wait_before = this->is_waiting_for_prov_gate_();

  if (this->consume_prov_gate_(data))
    return;

  ShellyBluButton::on_bthome_data(data);

  const bool press_consumed_by_gate =
      (read_wait_before && !this->is_waiting_for_button_press_()) ||
      (prov_wait_before && !this->is_waiting_for_prov_gate_());

  if (!bthome_is_new_packet_id(has_last_packet_id_rc_, last_packet_id_rc_, data.packet_id))
    return;
  last_packet_id_rc_ = data.packet_id;
  has_last_packet_id_rc_ = true;

  const uint8_t event_count = data.button_event_count > BtHomeData::MAX_BUTTON_EVENTS
                                  ? BtHomeData::MAX_BUTTON_EVENTS
                                  : data.button_event_count;

  for (uint8_t i = 0; i < event_count; i++) {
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
    ESP_LOGD(TAG, "Button [%s] button_%u event: %s (0x%02X)",
             format_mac(m).c_str(), i + 1, event_to_str_(ev), ev);

    event_cbs_[i][idx].call();
  }
}

}  // namespace shelly_blu_rc_button_4
}  // namespace esphome
