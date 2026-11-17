#pragma once

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_rc_button_4 {

class ShellyBluRcButton4 : public shelly_blu_bridge::ShellyBluButton {
 public:
  bool needs_connection() const override;
  void start_provisioning() override;
  bool needs_encryption() const override;
  bool on_status_19_disconnect() override;
  void on_disconnected() override;
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;

  void set_ble_pairing_passkey(uint32_t p) { this->set_ble_passkey(p); }

  void add_on_button_event_callback(uint8_t button_index, uint8_t event_code, std::function<void()> &&cb);

 private:
  static const uint8_t BUTTON_COUNT = 4;
  static const uint8_t EVENT_COUNT = 8;

  static int event_index_(uint8_t event_code);
  static const char *event_to_str_(uint8_t event_code);
  bool has_any_button_activity_(const shelly_blu_bridge::BtHomeData &data) const;

  uint8_t last_packet_id_rc_ = 0;
  bool has_last_packet_id_rc_ = false;
  bool prov_gate_active_() const override;

  bool waiting_for_provisioning_press_ = false;
  uint32_t provisioning_wait_started_ms_ = 0;
  CallbackManager<void()> event_cbs_[BUTTON_COUNT][EVENT_COUNT];

 protected:
  bool dispatches_per_button_events_() const override { return true; }
  bool require_encryption_for_device_info_() const override { return true; }
};

class ShellyBluRcButton4EventTrigger : public Trigger<> {
 public:
  ShellyBluRcButton4EventTrigger(ShellyBluRcButton4 *button, uint8_t button_index, uint8_t event_code) {
    button->add_on_button_event_callback(button_index, event_code, [this]() { this->trigger(); });
  }
};

}  // namespace shelly_blu_rc_button_4
}  // namespace esphome
