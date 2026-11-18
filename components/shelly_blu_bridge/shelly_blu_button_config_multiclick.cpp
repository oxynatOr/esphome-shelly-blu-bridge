#include "shelly_blu_button.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

// The write and its verification are the MulticlickTask (shelly_blu_device_info_tasks.h).

void ShellyBluButton::set_multiclick_speed(uint8_t speed) {
  if (speed > 5) {
    ESP_LOGE(TAG, "Invalid multiclick speed %u (must be 0-5)", speed);
    return;
  }
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  if (speed == ensure_multiclick_().speed()) {
    ESP_LOGI(TAG, "announce: multiclick: already_set idx=%u delay_ms=%u", speed, MULTICLICK_SPEEDS_MS[speed]);
    ensure_multiclick_().publish_entities();
    return;
  }

  ensure_multiclick_().request(speed);
  this->start_task_(multiclick_task_, ButtonConfigPhase::MULTICLICK);

  ESP_LOGD(TAG, "config: multiclick requested target_idx=%u delay_ms=%u", speed,
           MULTICLICK_SPEEDS_MS[speed]);
  // Rolls back the pending state as well, and — unlike before — actually clears
  // config_phase_, which used to stay on MULTICLICK and block every later attempt.
  request_config_press_("this confirms the multiclick speed change");
  this->set_timeout("multiclick_button_press_timeout", CONFIG_PRESS_TIMEOUT_MS, [this]() {
    if (!waiting_for_button_press_ || config_phase_ != ButtonConfigPhase::MULTICLICK)
      return;
    ensure_multiclick_().cancel_pending();
    ensure_multiclick_().publish_entities();
    abort_config_("no button press arrived in time",
                  "press the device button while the bridge asks for it");
  });
}

void ShellyBluButton::cycle_multiclick_speed() {
  uint8_t base = ensure_multiclick_().pending() ? ensure_multiclick_().desired() : ensure_multiclick_().speed();
  set_multiclick_speed((base + 1) % 6);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
