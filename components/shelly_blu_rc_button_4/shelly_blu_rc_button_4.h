#pragma once

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_rc_button_4 {

class ShellyBluRcButton4 : public shelly_blu_bridge::ShellyBluButton {
 public:
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;


  void add_on_button_event_callback(uint8_t button_index, uint8_t event_code, std::function<void()> &&cb);

 private:
  static const uint8_t BUTTON_COUNT = 4;
  static const uint8_t EVENT_COUNT = 8;

  static int event_index_(uint8_t event_code);
  static const char *event_to_str_(uint8_t event_code);

  uint8_t last_packet_id_rc_ = 0;
  bool has_last_packet_id_rc_ = false;

  CallbackManager<void()> event_cbs_[BUTTON_COUNT][EVENT_COUNT];

 protected:
  bool dispatches_per_button_events_() const override { return true; }
  // The info read gives the firmware, multiclick speed and mode flags right, but the JWT, key and bootloader MAC are
  // at other handles on this model.
  bool device_info_reads_identity_() const override { return false; }
  const char *pairing_mode_hint_() const override {
    return "hold two buttons together for ~10 s until the remote enters pairing mode, then try again";
  }
  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    static const shelly_blu_bridge::ProvisioningGate gate{
        "HOLD A BUTTON ON THE REMOTE NOW",
        "HOLD A BUTTON",
        "hold it ~10s, until the remote enters pairing mode",
        "then press any button once when the bridge asks",
        "rc4_provisioning_press_timeout"};
    static const shelly_blu_bridge::ProvisioningProfile p{.info_requires_encryption = true, .gate = &gate};
    return p;
  }
};

class ShellyBluRcButton4EventTrigger : public Trigger<> {
 public:
  ShellyBluRcButton4EventTrigger(ShellyBluRcButton4 *button, uint8_t button_index, uint8_t event_code) {
    button->add_on_button_event_callback(button_index, event_code, [this]() { this->trigger(); });
  }
};

}  // namespace shelly_blu_rc_button_4
}  // namespace esphome
