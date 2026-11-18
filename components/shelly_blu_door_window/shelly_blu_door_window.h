#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_door_window {

// Shelly BLU Door/Window (SBDW-002C): reed contact, accelerometer (tilt angle),
// light sensor and one button. Purely trigger-based unless beacon mode is enabled —
// nothing is advertised while the device is idle.
//
// Shares the ShellyBluButton base for the Shelly BLU GATT profile (bonding,
// provisioning, reading the bindkey from eb0fb41b-…, beacon mode, factory reset) and
// adds the device-specific BTHome dispatch: window (0x2D), illuminance (0x05),
// rotation (0x3F), button (0x3A) and the device-id frame (0xF0/0xF1).
//
// Protocol details and the capture they come from: local/_logs/Shelly BLU Door Window/SPEC.md
class ShellyBluDoorWindow : public shelly_blu_bridge::ShellyBluBtHomeDevice {
 public:
  // BTHome device type id advertised in object 0xF0. Never match on the provisioning
  // JWT claim "m" — on this device it wrongly says SBDW-002D (SPEC section 1).
  static const uint16_t DEVICE_TYPE_ID = 0x0002;

  void setup() override;
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;

  void set_ble_pairing_passkey(uint32_t p) { this->set_ble_passkey(p); }

  void set_window_sensor(binary_sensor::BinarySensor *s) { window_sensor_ = s; }
  void set_illuminance_sensor(sensor::Sensor *s) { illuminance_sensor_ = s; }
  void set_rotation_sensor(sensor::Sensor *s) { rotation_sensor_ = s; }
  void set_counter_sensor(sensor::Sensor *s) { counter_sensor_ = s; }
  void set_mic_failures_sensor(sensor::Sensor *s) { mic_failures_sensor_ = s; }
  // Hides the base setter on purpose: the firmware comes from the BTHome device-id frame. With the base
  // sensor set, every connection would also start a firmware read, and this device refuses connections
  // outside pairing mode.
  void set_firmware_version_sensor(text_sensor::TextSensor *s) { firmware_sensor_ = s; }

  // event_code: 0x01 press, 0x80 hold. A hold reported as 0xFE by firmware older than
  // 1.0.20 is normalised to 0x80 before the callbacks are looked up.
  void add_on_button_event_callback(uint8_t event_code, std::function<void()> &&cb);

 protected:
  // Provisioning and encryption are two separate steps on this device: it only applies the BTHome passkey
  // after the user has pressed its button, so the bridge stops between the bond and the passkey write and
  // waits for that press. While idle it advertises nothing, so waiting for the next advertisement could
  // stall until someone opens the window: the key read is kicked with a timer once the reboot is over.
  // Outside pairing mode the device terminates the connection itself (status 19) before bonding gets
  // anywhere. In the capture the bond only succeeded while the device advertised flags 0x0011 (SPEC
  // sections 3 and 8), so the bridge waits for that flag first.
  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    static const shelly_blu_bridge::ProvisioningProfile p{.requires_button_press = true,
                                                          .kick_read_key_connect = true,
                                                          .requires_pairing_mode = true};
    return p;
  }

  // Same two-step flow as the button family, but spell out that the second press comes
  // after the bond, not during it.
  void announce_provisioning_instructions_() override;

  void publish_mic_failure_();

  static const uint8_t EVENT_PRESS = 0x01;
  static const uint8_t EVENT_HOLD = 0x80;

  binary_sensor::BinarySensor *window_sensor_ = nullptr;
  sensor::Sensor *illuminance_sensor_ = nullptr;
  sensor::Sensor *rotation_sensor_ = nullptr;
  sensor::Sensor *counter_sensor_ = nullptr;
  sensor::Sensor *mic_failures_sensor_ = nullptr;
  text_sensor::TextSensor *firmware_sensor_ = nullptr;

  CallbackManager<void()> press_cbs_;
  CallbackManager<void()> hold_cbs_;

  // Dedupe state, independent of the base class so provisioning flows cannot skew it.
  bool has_last_packet_id_ = false;
  uint8_t last_packet_id_dw_ = 0;

  uint32_t mic_failures_ = 0;
};

class ShellyBluDoorWindowEventTrigger : public Trigger<> {
 public:
  ShellyBluDoorWindowEventTrigger(ShellyBluDoorWindow *device, uint8_t event_code) {
    device->add_on_button_event_callback(event_code, [this]() { this->trigger(); });
  }
};

}  // namespace shelly_blu_door_window
}  // namespace esphome
