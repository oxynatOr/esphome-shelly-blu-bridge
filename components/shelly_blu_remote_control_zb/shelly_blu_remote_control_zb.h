#pragma once

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_remote_control_zb {

// Shelly BLU Remote Control ZB (SBRC-005B): 2 push buttons + scroll wheel +
// 3-axis magic wand, 4 selectable channels. Shares the ShellyBluButton base
// (provisioning / device-info / beacon / factory-reset) and adds the
// device-specific BTHome dispatch: 2 buttons (0x3A), wheel (0x3C), rotation
// (0x3F), active channel (0x60).
class ShellyBluRemoteControlZb : public shelly_blu_bridge::ShellyBluBtHomeDevice {
 public:
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;
  // The info read is written for the Button1 family (fixed GATT handles). On this model it returns nonsense and
  // never ends cleanly, so the button says so instead.
  void trigger_device_info_read() override;


  // Per-button event callbacks (button_index 0..1, event_code 0x01 press / 0x80 hold).
  void add_on_button_event_callback(uint8_t button_index, uint8_t event_code, std::function<void()> &&cb);
  // Scroll-wheel callback. Argument = signed step count: positive = right/CW, negative = left/CCW.
  void add_on_wheel_callback(std::function<void(int)> &&cb) { wheel_cb_.add(std::move(cb)); }

  void set_active_channel_sensor(sensor::Sensor *s) { active_channel_sensor_ = s; }
  void set_rotation_sensor(uint8_t axis, sensor::Sensor *s) {
    if (axis < MAX_ROTATION_AXES) rotation_sensor_[axis] = s;
  }

 private:
  static const uint8_t BUTTON_COUNT = 2;
  static const uint8_t EVENT_COUNT = 2;  // press, hold
  static const uint8_t MAX_ROTATION_AXES = 3;

  static int event_index_(uint8_t event_code);
  static const char *event_to_str_(uint8_t event_code);

  uint8_t last_packet_id_rc_ = 0;
  bool has_last_packet_id_rc_ = false;


  CallbackManager<void()> event_cbs_[BUTTON_COUNT][EVENT_COUNT];
  CallbackManager<void(int)> wheel_cb_;

  sensor::Sensor *active_channel_sensor_ = nullptr;
  sensor::Sensor *rotation_sensor_[MAX_ROTATION_AXES] = {nullptr, nullptr, nullptr};

 protected:
  bool dispatches_per_button_events_() const override { return true; }
  const char *pairing_mode_hint_() const override {
    return "press a button 4 times quickly until the remote enters pairing mode, then try again";
  }
  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    static const shelly_blu_bridge::ProvisioningGate gate{
        "PRESS A BUTTON 4x ON THE REMOTE NOW",
        "PRESS A BUTTON 4x",
        "four quick presses put the remote into pairing mode",
        "then press any button once when the bridge asks",
        "rczb_provisioning_press_timeout"};
    static const shelly_blu_bridge::ProvisioningProfile p{.supports_encrypted_bthome = false,
                                                          .passkey_write_without_response = true,
                                                          .info_requires_encryption = true,
                                                          .gate = &gate};
    return p;
  }
  // Verified from a btsnoop capture after provisioning with the official app: every frame stays
  // device_info=0x44. The "ZB" encryption is ZigBee-only; the BLE broadcast is always plaintext (hence
  // supports_encrypted_bthome = false). SBRC-005B applies the passkey but never ACKs the write, so it
  // is written via Write-Without-Response.
  // NOTE: MITM/authenticated bonding was tried and REJECTED by the device with SMP
  // "Pairing Not Supported" (status=1285). This device is Just-Works only → do NOT
  // request an authenticated bond.
};

class ShellyBluRemoteControlZbEventTrigger : public Trigger<> {
 public:
  ShellyBluRemoteControlZbEventTrigger(ShellyBluRemoteControlZb *device, uint8_t button_index, uint8_t event_code) {
    device->add_on_button_event_callback(button_index, event_code, [this]() { this->trigger(); });
  }
};

class ShellyBluRemoteControlZbWheelTrigger : public Trigger<int> {
 public:
  explicit ShellyBluRemoteControlZbWheelTrigger(ShellyBluRemoteControlZb *device) {
    device->add_on_wheel_callback([this](int steps) { this->trigger(steps); });
  }
};

}  // namespace shelly_blu_remote_control_zb
}  // namespace esphome
