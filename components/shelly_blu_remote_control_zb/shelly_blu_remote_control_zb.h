#pragma once

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_remote_control_zb {

// Shelly BLU Remote Control ZB (SBRC-005B): 2 push buttons + scroll wheel +
// 3-axis magic wand, 4 selectable channels. Shares the ShellyBluButton base
// (provisioning / device-info / beacon / factory-reset) and adds the
// device-specific BTHome dispatch: 2 buttons (0x3A), wheel (0x3C), rotation
// (0x3F), active channel (0x60).
class ShellyBluRemoteControlZb : public shelly_blu_bridge::ShellyBluButton {
 public:
  bool needs_connection() const override;
  void start_provisioning() override;
  bool needs_encryption() const override;
  bool on_status_19_disconnect() override;
  void on_disconnected() override;
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;

  void set_ble_pairing_passkey(uint32_t p) { this->set_ble_passkey(p); }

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
  bool has_any_button_activity_(const shelly_blu_bridge::BtHomeData &data) const;

  uint8_t last_packet_id_rc_ = 0;
  bool has_last_packet_id_rc_ = false;
  bool prov_gate_active_() const override;
  // Verified from a btsnoop capture after provisioning with the official app: every frame
  // stays device_info=0x44. The "ZB" encryption is ZigBee-only; the BLE broadcast is
  // always plaintext.
  bool supports_encrypted_bthome_() const override { return false; }

  bool waiting_for_provisioning_press_ = false;
  uint32_t provisioning_wait_started_ms_ = 0;

  CallbackManager<void()> event_cbs_[BUTTON_COUNT][EVENT_COUNT];
  CallbackManager<void(int)> wheel_cb_;

  sensor::Sensor *active_channel_sensor_ = nullptr;
  sensor::Sensor *rotation_sensor_[MAX_ROTATION_AXES] = {nullptr, nullptr, nullptr};

 protected:
  bool dispatches_per_button_events_() const override { return true; }
  bool require_encryption_for_device_info_() const override { return true; }
  // SBRC-005B applies the passkey but never ACKs the write → use Write-Without-Response.
  bool passkey_write_without_response_() const override { return true; }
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
