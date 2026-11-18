#pragma once

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_wall_switch_4 {

// Shelly BLU Wall Switch 4 (SBBT-104CEU). Every BTHome frame carries four 0x3A objects, one per button in
// fixed order; 0x00 means "no event on this button". Pairing and provisioning use the shared
// ShellyBluButton flow (pairing-mode gate, bond, passkey write, key read).
class ShellyBluWallSwitch4 : public shelly_blu_bridge::ShellyBluBtHomeDevice {
 public:
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;

  void set_ble_pairing_passkey(uint32_t p) { this->set_ble_passkey(p); }

  // The official app does every step after the bond on an ENCRYPTED link: LE Start Encryption goes out
  // 30-60 ms after each connect, and the passkey is written only after that (capture, connection 5). The
  // bridge's default writes the passkey on a plain link, and then the device drops every later connection
  // with reason 0x05 (observed on this model, same as on the H&T). So encrypt in every provisioning and
  // config phase, the passkey write included.
  bool needs_encryption() const override {
    if (this->get_prov_phase_() != ProvPhase::NONE)
      return true;  // BOND, WRITE_PASSKEY, READ_KEY, ...
    if (this->get_config_phase_() != ButtonConfigPhase::NONE)
      return true;
    return ShellyBluBtHomeDevice::needs_encryption();
  }

  void add_on_button_event_callback(uint8_t button_index, uint8_t event_code, std::function<void()> &&cb);

  // The base reads fixed Button1 handles, which on this model return other characteristics (a JWT fragment came
  // back as the bootloader MAC). This session reads by UUID instead: firmware 0x2A26, bootloader MAC 0x2A03, the
  // key (compared with the stored one, never printed), device time and the beacon flag.
  void trigger_device_info_read() override;

 protected:
  bool dispatches_per_button_events_() const override { return true; }
  enum class InfoStep : uint8_t { FIRMWARE, BOOTLOADER_MAC, KEY, TIME, BEACON, DONE };

  void on_device_settings_connected_() override;
  void on_device_settings_ended_(bool connected) override;
  void run_info_step_();
  void start_info_read_(bool uuid16, uint16_t uuid16_value, const uint8_t *uuid128_le, InfoStep which);

  InfoStep info_step_ = InfoStep::DONE;
  char firmware_text_[32] = {};
  bool have_firmware_ = false;
  uint8_t bootloader_mac_[6] = {};
  bool have_bootloader_mac_ = false;
  uint32_t device_time_s_ = 0;
  bool have_device_time_ = false;
  int beacon_flag_ = -1;
  int key_check_ = -1;  // 0 differs, 1 matches stored, 2 no stored key, 3 all zero


  // Outside pairing mode the device drops the connection with reason 0x05 (seen on hardware), and in
  // pairing mode it advertises flags 0x0011 about every 0.7 s (capture), so wait for that flag first.
  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    static const shelly_blu_bridge::ProvisioningProfile p{.requires_pairing_mode = true,
                                                          .press_gate_blocks_connect = false};
    return p;
  }

  // Pairing mode here is not the button family's long hold: four presses of any button, or two buttons
  // held together for 10 s (Shelly BLU Wall Switch 4 ZB API page). The window lasts one minute.
  void announce_provisioning_instructions_() override;

  static const uint8_t BUTTON_COUNT = 4;
  // press, double, triple, long, hold, long_double, long_triple. The API page lists no release event.
  static const uint8_t EVENT_COUNT = 7;

  static int event_index_(uint8_t event_code);
  static const char *event_to_str_(uint8_t event_code);

  uint8_t last_packet_id_ws_ = 0;
  bool has_last_packet_id_ws_ = false;
  CallbackManager<void()> event_cbs_[BUTTON_COUNT][EVENT_COUNT];
};

class ShellyBluWallSwitch4EventTrigger : public Trigger<> {
 public:
  ShellyBluWallSwitch4EventTrigger(ShellyBluWallSwitch4 *button, uint8_t button_index, uint8_t event_code) {
    button->add_on_button_event_callback(button_index, event_code, [this]() { this->trigger(); });
  }
};

}  // namespace shelly_blu_wall_switch_4
}  // namespace esphome
