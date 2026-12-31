#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include "../shelly_blu_bridge/shelly_blu_bt_home_device.h"
#include "motion_settings.h"

namespace esphome {
namespace shelly_blu_motion {

// Shelly BLU Motion ZB (SBMO-103Z): PIR motion sensor with a coarse light level and one button.
//
// Shares the ShellyBluBtHomeDevice base for the Shelly BLU GATT profile (bonding, provisioning, bindkey read-back,
// beacon mode, factory reset) and adds the BTHome dispatch: motion (0x21), light level (0x64: dark, twilight, bright),
// button (0x3A, short press only), battery (0x01) and the device-id frame (0xF0 / 0xF2).
class ShellyBluMotion : public shelly_blu_bridge::ShellyBluBtHomeDevice {
 public:
  // BTHome device type id advertised in object 0xF0, and the model id in the Allterco manufacturer data.
  static const uint16_t DEVICE_TYPE_ID = 0x0013;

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

  void set_motion_sensor(binary_sensor::BinarySensor *s) { this->motion_sensor_ = s; }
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

  // --- Settings stored in the device (motion_settings.h) ---
  void attach_number(uint8_t idx, number::Number *n) { this->numbers_[idx] = n; }
  void attach_select(uint8_t idx, select::Select *s) { this->selects_[idx] = s; }
  void attach_switch(uint8_t idx, switch_::Switch *s) { this->switches_[idx] = s; }
  // Queues the change and waits for the device to be reachable. Changes made while it waits go out on the same
  // connection. Afterwards every setting is read back, so the entities show what the device has.
  void write_setting(uint8_t idx, uint16_t value);
  // Firmware, bootloader MAC, key check, device time, beacon mode and every setting, in one session and by UUID.
  void trigger_device_info_read() override;

 protected:
  // The steps of one session, in order. SETTING steps run once per entry of the table.
  enum class Step : uint8_t { WRITE_SETTING, FIRMWARE, BOOTLOADER_MAC, KEY, TIME, BEACON, READ_SETTING, DONE };

  // The device drops an unknown peer outside pairing mode on the related models, and it also advertises on every motion:
  // without waiting for the pairing-mode flag a motion would start the bond far too early.
  // It is reachable after a press, a motion event and at its beacon, so a config request connects on whichever is first.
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

  binary_sensor::BinarySensor *motion_sensor_ = nullptr;
  binary_sensor::BinarySensor *connectivity_sensor_ = nullptr;
  text_sensor::TextSensor *light_level_sensor_ = nullptr;
  text_sensor::TextSensor *firmware_sensor_ = nullptr;
  sensor::Sensor *counter_sensor_ = nullptr;
  sensor::Sensor *mic_failures_sensor_ = nullptr;
  sensor::Sensor *battery_sensor_out_ = nullptr;
  number::Number *numbers_[SETTING_COUNT] = {};
  select::Select *selects_[SETTING_COUNT] = {};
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

class ShellyBluMotionPressTrigger : public Trigger<> {
 public:
  explicit ShellyBluMotionPressTrigger(ShellyBluMotion *device) {
    device->add_on_press_callback([this]() { this->trigger(); });
  }
};

// The settings as Home Assistant entities. None publishes what was asked for: the state follows the value the device
// reports after the write, so a rejected or missed change shows up as the old value.
class ShellyBluMotionNumber : public number::Number {
 public:
  ShellyBluMotionNumber(ShellyBluMotion *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != SETTING_NONE)
      parent->attach_number(this->idx_, this);
  }

 protected:
  void control(float value) override { this->parent_->write_setting(this->idx_, (uint16_t) lroundf(value)); }
  ShellyBluMotion *parent_;
  uint8_t idx_;
};

// The option index is the value on the device.
class ShellyBluMotionSelect : public select::Select {
 public:
  ShellyBluMotionSelect(ShellyBluMotion *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != SETTING_NONE)
      parent->attach_select(this->idx_, this);
  }

 protected:
  void control(size_t index) override { this->parent_->write_setting(this->idx_, (uint16_t) index); }
  ShellyBluMotion *parent_;
  uint8_t idx_;
};

class ShellyBluMotionSwitch : public switch_::Switch {
 public:
  ShellyBluMotionSwitch(ShellyBluMotion *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != SETTING_NONE)
      parent->attach_switch(this->idx_, this);
  }

 protected:
  void write_state(bool state) override { this->parent_->write_setting(this->idx_, state ? 1 : 0); }
  ShellyBluMotion *parent_;
  uint8_t idx_;
};

}  // namespace shelly_blu_motion
}  // namespace esphome
