#include "shelly_blu_button.h"
#include "common_format.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

const uint8_t ShellyBluButton::UUID_BUZZER_ENABLE_LE[16] = {
  0x35, 0xbf, 0x78, 0xdd,
  0x80, 0x76,
  0x4e, 0x48,
  0xad, 0x86,
  0x1b, 0xc1, 0xe7, 0x73, 0x8e, 0x14
};
const uint8_t ShellyBluButton::UUID_BEACON_MODE_LE[16] = {
  0x7e, 0x95, 0x9e, 0xcb,
  0x2d, 0x95,
  0x61, 0x47,
  0xa7, 0xe1,
  0x44, 0x16, 0x49, 0x4a, 0x5b, 0xfa
};
// d56a3410-115e-41d1-945b-3a7f189966a1 (little-endian). The bytes used to be in GUID order (first three
// groups swapped, rest not), which NimBLE never matches; nothing used the constant until the H&T info read.
const uint8_t ShellyBluButton::UUID_DEVICE_TIME_LE[16] = {
  0xa1, 0x66, 0x99, 0x18, 0x7f, 0x3a, 0x5b, 0x94,
  0xd1, 0x41, 0x5e, 0x11, 0x10, 0x34, 0x6a, 0xd5
};

uint16_t ShellyBluButton::get_multiclick_delay_ms() const {
  if (multiclick_task_.speed() > 5)
    return 300;
  return MULTICLICK_SPEEDS_MS[multiclick_task_.speed()];
}

const char *ShellyBluButton::event_to_str(uint8_t event) {
  switch (event) {
    case 0x00:
      return "none";
    case 0x01:
      return "press";
    case 0x02:
      return "double_press";
    case 0x03:
      return "triple_press";
    case 0x04:
      return "long_press";
    case 0x05:
      return "long_double_press";
    case 0x06:
      return "long_triple_press";
    case 0x80:
      return "hold";
    case 0xFE:
      return "hold (legacy)";
    default:
      return "unknown";
  }
}

void ShellyBluButton::on_bthome_events_(const BtHomeData &data) {
  if (!data.has_button_event)
    return;

  if (!bthome_is_new_packet_id(has_last_packet_id_, last_packet_id_, data.packet_id))
    return;
  last_packet_id_ = data.packet_id;
  has_last_packet_id_ = true;
  last_event_ = data.button_event;

  if (data.button_event == static_cast<uint8_t>(ButtonEvent::NONE))
    return;

  if (!dispatches_per_button_events_()) {
    const uint8_t *m = this->peer_addr_;
    ESP_LOGD(TAG, "Button [%s] event: %s (0x%02X)",
             format_mac(m).c_str(),
             event_to_str(data.button_event), data.button_event);
  }

  switch (static_cast<ButtonEvent>(data.button_event)) {
    case ButtonEvent::PRESS:
      press_cb_.call();
      break;
    case ButtonEvent::DOUBLE_PRESS:
      double_press_cb_.call();
      break;
    case ButtonEvent::TRIPLE_PRESS:
      triple_press_cb_.call();
      break;
    case ButtonEvent::LONG_PRESS:
      long_press_cb_.call();
      break;
    case ButtonEvent::HOLD:
    case ButtonEvent::HOLD_LEGACY:
      hold_cb_.call();
      break;
    case ButtonEvent::LONG_DOUBLE_PRESS:
    case ButtonEvent::LONG_TRIPLE_PRESS:
      // Known events with no single-button callback; the multi-button models dispatch them per button.
      break;
    default:
      ESP_LOGW(TAG, "Unknown button event: 0x%02X", data.button_event);
      break;
  }
}

void ShellyBluButton::on_idle_connected_() {
  if (device_info_task_.has_firmware_sensor() && !device_info_task_.firmware_read()) {
    ESP_LOGD(TAG, "device_info: auto_read_firmware start");
    device_info_task_.auto_read_firmware(*this);
  }
}

void ShellyBluButton::fill_state_cache_(ButtonStateCache &cache) const {
  cache.multiclick_speed = multiclick_task_.speed();
  cache.flags = 0;
  if (buzzer_task_.enabled())
    cache.flags |= CACHE_FLAG_BUZZER_ENABLED;
  if (beacon_task_.enabled())
    cache.flags |= CACHE_FLAG_BEACON_ENABLED;
  cache.max_clicks = device_info_task_.max_clicks();
  cache.status_byte = device_info_task_.status_byte();
}

void ShellyBluButton::apply_state_cache_(const ButtonStateCache &cache) {
  if (cache.multiclick_speed <= 5)
    multiclick_task_.restore_speed(cache.multiclick_speed);
  buzzer_task_.restore((cache.flags & CACHE_FLAG_BUZZER_ENABLED) != 0);
  beacon_task_.restore((cache.flags & CACHE_FLAG_BEACON_ENABLED) != 0);
  device_info_task_.restore(cache.max_clicks, cache.status_byte);
}

void ShellyBluButton::publish_cached_settings_() {
  multiclick_task_.publish_entities();
  device_info_task_.publish_max_clicks();
  buzzer_task_.publish_state();
  beacon_task_.publish_state();
}

void ShellyBluButtonMulticlickSelect::control(const std::string &value) {
  if (!device_)
    return;

  for (uint8_t i = 0; i < 6; i++) {
    if (value == MULTICLICK_OPTIONS[i]) {
      device_->set_multiclick_speed(i);
      return;
    }
  }
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
