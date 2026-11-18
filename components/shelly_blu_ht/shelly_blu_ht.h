#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/number/number.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_ht {

// Shelly BLU H&T ZB (SBHT-203C): temperature and humidity sensor with one button.
//
// Shares the ShellyBluBtHomeDevice base for the Shelly BLU GATT profile (bonding, provisioning,
// bindkey read-back, factory reset) and adds the device-specific BTHome dispatch:
// temperature (0x45, 0.1 degC), humidity (0x2E, whole percent), button (0x3A), battery
// (0x01) and the device-id frame (0xF0 / 0xF2, firmware as three bytes).
//
// Capture and findings: local/_logs/Shelly HT/
class ShellyBluHt : public shelly_blu_bridge::ShellyBluBtHomeDevice {
 public:
  // BTHome device type id advertised in object 0xF0 (and as the model id in the Allterco
  // manufacturer data).
  static const uint16_t DEVICE_TYPE_ID = 0x0011;

  void setup() override;
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;

  void set_ble_pairing_passkey(uint32_t p) { this->set_ble_passkey(p); }

  // The official app does every step after the bond on an ENCRYPTED link: it sends LE Start
  // Encryption 30-70 ms after connecting, and writes the passkey only after that (capture,
  // connection 5). The bridge's default writes the passkey on a plain link and then every
  // later connection is dropped by the device (reason 0x05). So encrypt in every provisioning
  // phase, the passkey write included, and in every config phase.
  bool needs_encryption() const override {
    if (this->get_prov_phase_() != ProvPhase::NONE)
      return true;  // BOND, WRITE_PASSKEY, READ_KEY, ...
    if (this->get_config_phase_() != ButtonConfigPhase::NONE)
      return true;
    return ShellyBluBtHomeDevice::needs_encryption();
  }

  void set_temperature_sensor(sensor::Sensor *s) { temperature_sensor_ = s; }
  void set_humidity_sensor(sensor::Sensor *s) { humidity_sensor_ = s; }
  void set_counter_sensor(sensor::Sensor *s) { counter_sensor_ = s; }
  void set_mic_failures_sensor(sensor::Sensor *s) { mic_failures_sensor_ = s; }
  // Hides the base setter on purpose: the firmware comes from the BTHome device-id frame (0xF2), and the
  // base's automatic firmware read at connect time uses the Button1 handle layout, not this model's.
  void set_firmware_version_sensor(text_sensor::TextSensor *s) { firmware_sensor_ = s; }
  // Hides the base setter on purpose: the stale check needs the pointer too, to blank the value.
  void set_battery_sensor(sensor::Sensor *s) {
    this->battery_sensor_out_ = s;
    ShellyBluBtHomeDevice::set_battery_sensor(s);
  }

  // --- Stale detection ---
  // The H&T sends a beacon every 60 s. After stale_timeout_ms without any frame the measurements are
  // published as unknown (a dead battery or a device out of range would otherwise leave the last values
  // in Home Assistant for ever) and the connectivity sensor goes off. 0 switches it off.
  void set_stale_timeout(uint32_t ms) { this->stale_timeout_ms_ = ms; }
  void set_connectivity_sensor(binary_sensor::BinarySensor *s) { this->connectivity_sensor_ = s; }

  // event_code: 0x01 press, 0x80 hold (0xFE from old firmware is normalised to 0x80).
  void add_on_button_event_callback(uint8_t event_code, std::function<void()> &&cb);

  // --- Measurement offsets (GATT, int16 little endian, read/write) ---
  //   0de178e5-a95d-4988-b042-7145d540a000  temperature offset, 0.1 degC
  //   0de178e5-a95d-4988-b042-7145d540a002  humidity offset, 1 %
  // Both need a connection, so a change waits for the device to be reachable (a button press, or its
  // next 60 s beacon), writes, reads both values back and publishes what the device reports.
  static constexpr float TEMPERATURE_OFFSET_LIMIT = 10.0f;  // degC, our choice: the device's own limit is unknown
  static constexpr float HUMIDITY_OFFSET_LIMIT = 20.0f;     // %, same
  void set_temperature_offset_entity(number::Number *n) { temperature_offset_number_ = n; }
  void set_humidity_offset_entity(number::Number *n) { humidity_offset_number_ = n; }
  void set_temperature_offset(float celsius);
  void set_humidity_offset(float percent);
  void read_offsets();
  // Everything the official app reads after encrypting (firmware 0x2A26, bootloader MAC 0x2A03,
  // key eb0fb41b..., device time d56a3410..., mode flag 68348d04...) plus both offsets, in one session.
  // The handles differ from the Button1 layout, so every read goes by UUID.
  void read_info();

 protected:
  static const uint8_t UUID_TEMPERATURE_OFFSET_LE[16];
  static const uint8_t UUID_HUMIDITY_OFFSET_LE[16];

  static const uint8_t UUID_MODE_FLAG_LE[16];

  enum class SettingsStep : uint8_t {
    WRITE_TEMPERATURE,
    WRITE_HUMIDITY,
    READ_FIRMWARE,
    READ_BOOTLOADER_MAC,
    READ_KEY,
    READ_TIME,
    READ_MODE_FLAG,
    READ_TEMPERATURE,
    READ_HUMIDITY,
    DONE
  };

  void begin_settings_(bool write_temperature, int16_t temperature_raw, bool write_humidity, int16_t humidity_raw,
                       bool read_info, const char *what_for);
  void on_device_settings_connected_() override;
  void on_device_settings_ended_(bool connected) override;
  void run_settings_step_();
  void write_offset_(const uint8_t *uuid_le, int16_t raw, const char *name);
  void read_offset_(const uint8_t *uuid_le, bool humidity);
  void publish_offsets_();
  void publish_info_();
  void start_info_read_(bool uuid16, uint16_t uuid16_value, const uint8_t *uuid128_le, SettingsStep which);

  // The H&T beacons every 60 s, so a settings request does not wait for the press: whichever comes first
  // (the press or the next beacon) connects.
  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    static const shelly_blu_bridge::ProvisioningProfile p{.press_gate_blocks_connect = false};
    return p;
  }

  // No gate on the pairing-mode flag (0x0011): in live tests the H&T sends it too rarely and
  // too briefly for the bridge to see it (2 of 106 frames in the capture, absent in a 2 minute
  // hold), so waiting for it stalled provisioning. The bridge connects directly instead.

  // One hold puts the device into pairing mode; in the capture the passkey write followed
  // without a second button press.
  void announce_provisioning_instructions_() override;
  const char *pairing_mode_hint_() const override { return "press its button 4 times (or hold it 10 s) until pairing mode starts, then try again"; }

  void publish_mic_failure_();
  void mark_alive_();
  void check_stale_();

  static const uint8_t EVENT_PRESS = 0x01;
  static const uint8_t EVENT_HOLD = 0x80;

  sensor::Sensor *temperature_sensor_ = nullptr;
  sensor::Sensor *humidity_sensor_ = nullptr;
  sensor::Sensor *counter_sensor_ = nullptr;
  sensor::Sensor *mic_failures_sensor_ = nullptr;
  text_sensor::TextSensor *firmware_sensor_ = nullptr;

  CallbackManager<void()> press_cbs_;
  CallbackManager<void()> hold_cbs_;

  // Dedupe state, independent of the base class so provisioning flows cannot skew it.
  bool has_last_packet_id_ = false;
  uint8_t last_packet_id_ht_ = 0;

  uint32_t mic_failures_ = 0;

  binary_sensor::BinarySensor *connectivity_sensor_ = nullptr;
  sensor::Sensor *battery_sensor_out_ = nullptr;
  uint32_t stale_timeout_ms_ = 300000;
  uint32_t last_frame_ms_ = 0;
  bool stale_ = false;

  number::Number *temperature_offset_number_ = nullptr;
  number::Number *humidity_offset_number_ = nullptr;

  // Last values the device reported. Written by the BLE task, published from the main loop.
  float temperature_offset_ = NAN;
  float humidity_offset_ = NAN;
  bool have_temperature_offset_ = false;
  bool have_humidity_offset_ = false;

  // The pending request of the current session.
  bool write_temperature_ = false;
  bool write_humidity_ = false;
  int16_t temperature_raw_ = 0;
  int16_t humidity_raw_ = 0;
  bool read_info_ = false;

  // Device info of the last info session (BLE task writes, main loop publishes).
  char firmware_text_[32] = {};
  bool have_firmware_ = false;
  uint8_t bootloader_mac_[6] = {};
  bool have_bootloader_mac_ = false;
  uint32_t device_time_s_ = 0;
  bool have_device_time_ = false;
  int mode_flag_ = -1;
  int key_check_ = -1;  // 0 differs from the stored key, 1 matches, 2 nothing stored, 3 device key is all zero
  SettingsStep settings_step_ = SettingsStep::DONE;
  bool settings_ok_ = true;
};

class ShellyBluHtEventTrigger : public Trigger<> {
 public:
  ShellyBluHtEventTrigger(ShellyBluHt *device, uint8_t event_code) {
    device->add_on_button_event_callback(event_code, [this]() { this->trigger(); });
  }
};

// The two offsets as Home Assistant numbers. control() does not publish: the state follows the value
// the device reports after the write, so a rejected or missed change shows up as the old value.
class ShellyBluHtOffsetNumber : public number::Number {
 public:
  ShellyBluHtOffsetNumber(ShellyBluHt *parent, bool humidity) : parent_(parent), humidity_(humidity) {}

 protected:
  void control(float value) override {
    if (this->humidity_)
      this->parent_->set_humidity_offset(value);
    else
      this->parent_->set_temperature_offset(value);
  }

  ShellyBluHt *parent_;
  bool humidity_;
};

class ShellyBluHtReadInfoButton : public button::Button {
 public:
  explicit ShellyBluHtReadInfoButton(ShellyBluHt *parent) : parent_(parent) {}

 protected:
  void press_action() override { this->parent_->read_info(); }

  ShellyBluHt *parent_;
};

class ShellyBluHtReadOffsetsButton : public button::Button {
 public:
  explicit ShellyBluHtReadOffsetsButton(ShellyBluHt *parent) : parent_(parent) {}

 protected:
  void press_action() override { this->parent_->read_offsets(); }

  ShellyBluHt *parent_;
};

}  // namespace shelly_blu_ht
}  // namespace esphome
