#include "shelly_blu_button.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";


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

  if (speed == multiclick_speed_) {
    ESP_LOGI(TAG, "announce: multiclick: already_set idx=%u delay_ms=%u", speed, MULTICLICK_SPEEDS_MS[speed]);
    publish_multiclick_entities_();
    return;
  }

  desired_multiclick_speed_ = speed;
  previous_multiclick_speed_ = multiclick_speed_;
  pending_multiclick_write_ = true;
  verify_multiclick_after_write_ = false;
  multiclick_verify_reads_remaining_ = 0;
  config_phase_ = ButtonConfigPhase::MULTICLICK;

  ESP_LOGD(TAG, "config: multiclick requested target_idx=%u delay_ms=%u", speed,
           MULTICLICK_SPEEDS_MS[speed]);
  // Rolls back the pending state as well, and — unlike before — actually clears
  // config_phase_, which used to stay on MULTICLICK and block every later attempt.
  request_config_press_("this confirms the multiclick speed change");
  this->set_timeout("multiclick_button_press_timeout", CONFIG_PRESS_TIMEOUT_MS, [this]() {
    if (!waiting_for_button_press_ || config_phase_ != ButtonConfigPhase::MULTICLICK)
      return;
    pending_multiclick_write_ = false;
    verify_multiclick_after_write_ = false;
    multiclick_verify_reads_remaining_ = 0;
    desired_multiclick_speed_ = multiclick_speed_;
    publish_multiclick_entities_();
    abort_config_("no button press arrived in time",
                  "press the device button while the bridge asks for it");
  });
}

void ShellyBluButton::cycle_multiclick_speed() {
  uint8_t base = pending_multiclick_write_ ? desired_multiclick_speed_ : multiclick_speed_;
  set_multiclick_speed((base + 1) % 6);
}

void ShellyBluButton::write_multiclick_speed() {
  uint16_t display_ms = MULTICLICK_SPEEDS_MS[this->desired_multiclick_speed_];
  uint8_t payload = this->desired_multiclick_speed_;

  ESP_LOGD(TAG, "config: multiclick: write_start idx=%u delay_ms=%u uuid=35c8 payload_len=1",
           this->desired_multiclick_speed_,
           display_ms);
  ESP_LOGV(TAG, "config: multiclick: write_payload=%02X idx=%u", payload, payload);
  this->bridge_->gatt_write_char(UUID_MULTICLICK_SPEED_LE, &payload, sizeof(payload), [this](bool ok) {
    if (!ok) {
      ESP_LOGE(TAG, "config: multiclick: write_failed reason=uuid_not_found_or_rejected");
    }
    this->on_multiclick_write_complete(ok);
    if (!ok) {
      this->bridge_->disconnect();
    }
  });
}

void ShellyBluButton::on_multiclick_write_complete(bool success) {
  if (success) {
    verify_multiclick_after_write_ = true;
    multiclick_verify_reads_remaining_ = 3;
    ESP_LOGD(TAG, "config: multiclick: write_ok verify_scheduled=true");
    this->set_timeout("multiclick_verify_watchdog", 5000, [this]() {
      if (config_phase_ != ButtonConfigPhase::MULTICLICK || !verify_multiclick_after_write_)
        return;
      ESP_LOGW(TAG, "config: multiclick: verify_watchdog accepting_write idx=%u",
               desired_multiclick_speed_);
      multiclick_speed_ = desired_multiclick_speed_;
      pending_multiclick_write_ = false;
      verify_multiclick_after_write_ = false;
      multiclick_verify_reads_remaining_ = 0;
      publish_multiclick_entities_();
      save_state_cache_();
      this->bridge_->disconnect();
    });
    this->set_timeout("multiclick_verify_start", 60, [this]() {
      if (config_phase_ != ButtonConfigPhase::MULTICLICK || !verify_multiclick_after_write_)
        return;
      ESP_LOGD(TAG, "config: multiclick: verify_read_start");
      read_multiclick_speed();
    });
    return;
  } else {
    this->cancel_timeout("multiclick_verify_start");
    this->cancel_timeout("multiclick_verify_watchdog");
    pending_multiclick_write_ = false;
    verify_multiclick_after_write_ = false;
    multiclick_verify_reads_remaining_ = 0;
    desired_multiclick_speed_ = multiclick_speed_;
    publish_multiclick_entities_();
    ESP_LOGE(TAG, "announce: multiclick: failed reason=write_rejected");
  }

  this->set_timeout("disconnect_after_write", 200, [this]() {
    ESP_LOGD(TAG, "Disconnecting after config write");
    this->bridge_->disconnect();
  });
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
