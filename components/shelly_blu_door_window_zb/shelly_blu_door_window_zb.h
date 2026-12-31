#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include "../shelly_blu_bridge/shelly_blu_bt_home_device.h"
#include "door_window_zb_settings.h"

namespace esphome {
namespace shelly_blu_door_window_zb {

// Shelly BLU Door/Window Outdoor ZB (SBDW-302C) and Mini ZB (SBDW-203C): reed contact, tilt angle and one button. The
// Mini also has a light sensor: a coarse level and its two thresholds. Otherwise they behave the same.
//
// Another generation than the SBDW-002C (shelly_blu_door_window): the pairing flow and the settings are those of the
// other ZB models. Shares the ShellyBluBtHomeDevice base for the Shelly BLU GATT profile (bonding, provisioning, bindkey
// read-back, beacon mode, factory reset) and adds the BTHome dispatch: window (0x2D), tilt angle (0x3F), button (0x3A,
// short press only), light level (0x64, Mini), battery (0x01) and the device-id frame (0xF0 / 0xF2).
class ShellyBluDoorWindowZb : public shelly_blu_bridge::ShellyBluBtHomeDevice {
 public:
  // The id the model advertises in BTHome object 0xF0 and in the Allterco manufacturer data, and whether it has the
  // light sensor. Without one the light thresholds are never read: the characteristics do not exist.
  void set_model(uint16_t device_type_id, bool has_light) {
    this->device_type_id_ = device_type_id;
    this->has_light_ = has_light;
  }

  void setup() override;
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;

  // The official app does every step after the bond on an ENCRYPTED link: LE Start Encryption goes out about 50 ms after
  // each connect, the passkey and every setting are written after that (capture). On the H&T and the Wall Switch 4 a
  // passkey written on a plain link made the device drop every later connection, so encrypt in every phase here too.
  bool needs_encryption() const override {
    if (this->get_prov_phase_() != ProvPhase::NONE || this->get_config_phase_() != ButtonConfigPhase::NONE)
      return true;
    return ShellyBluBtHomeDevice::needs_encryption();
  }

  void set_window_sensor(binary_sensor::BinarySensor *s) { this->window_sensor_ = s; }
  void set_rotation_sensor(sensor::Sensor *s) { this->rotation_sensor_ = s; }
  void set_light_level_sensor(text_sensor::TextSensor *s) { this->light_level_sensor_ = s; }
  void set_connectivity_sensor(binary_sensor::BinarySensor *s) { this->connectivity_sensor_ = s; }
  void set_counter_sensor(sensor::Sensor *s) { this->counter_sensor_ = s; }
  void set_mic_failures_sensor(sensor::Sensor *s) { this->mic_failures_sensor_ = s; }
  // Hides the base setter on purpose: the base reads the firmware through the Button1 handle layout. Here it comes from
  // the device-id frame (0xF2) and from the info read by UUID.
  void set_firmware_version_sensor(text_sensor::TextSensor *s) { this->firmware_sensor_ = s; }
  // Hides the base setter on purpose: the stale check needs the pointer too, to blank the value.
  void set_battery_sensor(sensor::Sensor *s) {
    this->battery_sensor_out_ = s;
    ShellyBluBtHomeDevice::set_battery_sensor(s);
  }
  // After this long without a frame the states become unknown and the connectivity sensor goes off. 0 = never.
  void set_stale_timeout(uint32_t ms) { this->stale_timeout_ms_ = ms; }

  void add_on_press_callback(std::function<void()> &&cb) { this->press_cbs_.add(std::move(cb)); }

  // --- Settings stored in the device (door_window_zb_settings.h) ---
  void attach_number(uint8_t idx, number::Number *n) { this->numbers_[idx] = n; }
  void attach_switch(uint8_t idx, switch_::Switch *s) { this->switches_[idx] = s; }
  // Queues the change and waits for the device to be reachable. Changes made while it waits go out on the same
  // connection. Afterwards every setting is read back, so the entities show what the device has.
  void write_setting(uint8_t idx, uint16_t value);
  // Firmware, bootloader MAC, key check, device time, beacon mode and every setting, in one session and by UUID.
  void trigger_device_info_read() override;

 protected:
  // The steps of one session, in order. SETTING steps run once per entry of the table.
  enum class Step : uint8_t { WRITE_SETTING, FIRMWARE, BOOTLOADER_MAC, KEY, TIME, BEACON, READ_SETTING, DONE };

  // The device drops an unknown peer outside pairing mode on the related models, and it also advertises when
  // the window moves: without waiting for the pairing-mode flag that would start the bond far too early.
  // It is reachable after a press, a window event and at its beacon, so a config request connects on whichever is first.
  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    static const shelly_blu_bridge::ProvisioningProfile p{.requires_pairing_mode = true,
                                                          .press_gate_blocks_connect = false};
    return p;
  }
  void announce_provisioning_instructions_() override;
  const char *pairing_mode_hint_() const override {
    return "press its button 4 times (or hold it 10 s) until pairing mode starts, then try again";
  }

  void on_device_settings_connected_() override;
  void on_device_settings_ended_(bool connected) override;
  bool session_busy_() const;
  bool has_setting_(uint8_t idx) const { return this->has_light_ || !SETTINGS[idx].needs_light; }
  void run_step_();
  void read_(bool uuid16, uint16_t uuid16_value, const uint8_t *uuid128_le, Step which, uint8_t idx);
  void handle_read_(Step which, uint8_t idx, const uint8_t *data, uint16_t len);
  void log_session_result_();
  void publish_settings_();
  void publish_firmware_text_();

  void publish_mic_failure_();
  void mark_alive_();
  void check_stale_();

  static const uint8_t EVENT_PRESS = 0x01;

  uint16_t device_type_id_ = 0x0021;
  bool has_light_ = false;

  binary_sensor::BinarySensor *window_sensor_ = nullptr;
  binary_sensor::BinarySensor *connectivity_sensor_ = nullptr;
  sensor::Sensor *rotation_sensor_ = nullptr;
  text_sensor::TextSensor *light_level_sensor_ = nullptr;
  text_sensor::TextSensor *firmware_sensor_ = nullptr;
  sensor::Sensor *counter_sensor_ = nullptr;
  sensor::Sensor *mic_failures_sensor_ = nullptr;
  sensor::Sensor *battery_sensor_out_ = nullptr;
  number::Number *numbers_[SETTING_COUNT] = {};
  switch_::Switch *switches_[SETTING_COUNT] = {};

  CallbackManager<void()> press_cbs_;

  // Dedupe state, independent of the base class so provisioning flows cannot skew it.
  bool has_last_packet_id_ = false;
  uint8_t last_packet_id_ = 0;
  uint32_t mic_failures_ = 0;

  uint32_t stale_timeout_ms_ = 0;
  uint32_t last_frame_ms_ = 0;
  bool stale_ = false;

  // The changes to write, one bit per setting. Main loop only.
  uint8_t pending_ = 0;
  uint16_t pending_values_[SETTING_COUNT] = {};
  // What the device reported last, one bit per setting. Written by the BLE task, published from the main loop.
  uint8_t known_ = 0;
  uint16_t values_[SETTING_COUNT] = {};

  Step step_ = Step::DONE;
  uint8_t step_idx_ = 0;
  bool read_info_ = false;
  bool session_ok_ = true;

  char firmware_text_[32] = {};
  uint8_t bootloader_mac_[6] = {};
  bool have_bootloader_mac_ = false;
  uint32_t device_time_s_ = 0;
  int key_check_ = -1;  // 0 differs from the stored key, 1 matches, 2 nothing stored, 3 the device's key is all zero
};

class ShellyBluDoorWindowZbPressTrigger : public Trigger<> {
 public:
  explicit ShellyBluDoorWindowZbPressTrigger(ShellyBluDoorWindowZb *device) {
    device->add_on_press_callback([this]() { this->trigger(); });
  }
};

// The settings as Home Assistant entities. None publishes what was asked for: the state follows the value the device
// reports after the write, so a rejected or missed change shows up as the old value.
class ShellyBluDoorWindowZbNumber : public number::Number {
 public:
  ShellyBluDoorWindowZbNumber(ShellyBluDoorWindowZb *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != SETTING_NONE)
      parent->attach_number(this->idx_, this);
  }

 protected:
  void control(float value) override { this->parent_->write_setting(this->idx_, (uint16_t) lroundf(value)); }
  ShellyBluDoorWindowZb *parent_;
  uint8_t idx_;
};

class ShellyBluDoorWindowZbSwitch : public switch_::Switch {
 public:
  ShellyBluDoorWindowZbSwitch(ShellyBluDoorWindowZb *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != SETTING_NONE)
      parent->attach_switch(this->idx_, this);
  }

 protected:
  void write_state(bool state) override { this->parent_->write_setting(this->idx_, state ? 1 : 0); }
  ShellyBluDoorWindowZb *parent_;
  uint8_t idx_;
};

}  // namespace shelly_blu_door_window_zb
}  // namespace esphome
