#pragma once

// The multiclick speed and the device info read of the Button1 family.
//
// They belong together: after a multiclick write the speed is read back to verify it, and that read, like
// the one of the device info, continues into the same tail (mode flags, status, complete). So the
// MulticlickTask runs the write and the verification and hands the rest to the DeviceInfoTask, which
// also owns the read chain by fixed handle (firmware, JWT, key, bootloader MAC, multiclick, mode flags,
// status) and the firmware read that happens by itself on the first connection.
//
// Transitional like shelly_blu_switch_tasks.h: the fixed-handle reads use NimBLE directly.

#include "shelly_blu_switch_tasks.h"
#include "shelly_blu_task.h"

#include <string>

// NimBLE types, declared at global scope like the NimBLE headers do.
struct ble_gatt_error;
struct ble_gatt_attr;

namespace esphome {
namespace select {
class Select;
}  // namespace select
namespace text_sensor {
class TextSensor;
}  // namespace text_sensor

namespace shelly_blu_bridge {

// Multiclick speed table (index 0..5 -> debounce window in ms). Single source of truth shared by the
// config-write, device-info-read and select-publish paths.
inline constexpr uint16_t MULTICLICK_SPEEDS_MS[] = {800, 550, 300, 150, 90, 55};
// The select's option labels, same order.
extern const char *const MULTICLICK_OPTIONS[6];

class DeviceInfoTask;

// Device info read steps (multi-read state machine).
enum class DeviceInfoReadStep : uint8_t {
  IDLE,
  FIRMWARE,        // 0x0014 - Firmware Revision String
  JWT_PART1,       // 0x0023 - JWT Token Part 1 (max 245 bytes)
  JWT_PART2,       // 0x0025 - JWT Token Part 2 (~35 bytes)
  BTHOME_KEY,      // 0x0027 - BTHome Encryption Key (16 bytes)
  BOOTLOADER_MAC,  // 0x0021 - Bootloader/Identity MAC (6 bytes)
  MULTICLICK_READ, // UUID 35c8... - Multiclick speed index (0..5)
  MODE_FLAGS_READ, // 0x002B - Direct read: Mode Flags (Buzzer bit 0, Beacon bit 1)
  MAX_CLICKS_READ, // Reserved/undocumented on current firmware (read currently skipped)
  STATUS_READ,     // 0x001F - Direct read: Status Byte (battery, pairing, etc.)
  COMPLETE         // All reads done, ready to disconnect
};

// Writes the multiclick speed, then verifies it by reading it back (best effort).
class MulticlickTask : public ShellyBluTask {
 public:
  void set_info_task(DeviceInfoTask *info) { this->info_ = info; }
  void set_speed_sensor(text_sensor::TextSensor *s) { this->speed_sensor_ = s; }
  void set_select_entity(select::Select *s) { this->select_ = s; }

  uint8_t speed() const { return this->speed_; }
  uint8_t desired() const { return this->desired_; }
  bool pending() const { return this->pending_; }
  void restore_speed(uint8_t speed) { this->speed_ = speed; }
  // The user asked for `speed`; it is written once the task runs.
  void request(uint8_t speed) {
    this->desired_ = speed;
    this->previous_ = this->speed_;
    this->pending_ = true;
    this->verifying_ = false;
    this->verify_reads_left_ = 0;
  }
  // Rolls the request back (press never came, link dropped before the write).
  void cancel_pending() {
    this->pending_ = false;
    this->verifying_ = false;
    this->verify_reads_left_ = 0;
    this->desired_ = this->speed_;
  }
  // From loop() only; a task callback goes through ShellyBluTaskHost::task_defer().
  void publish_entities() const;

  // Called by the device info read when the multiclick speed arrived. Returns true when the read chain
  // goes on (it is not part of a verification, or the verification is over).
  bool handle_read(uint8_t speed_index, ShellyBluTaskHost &host);
  // The speed could not be read. Returns true when that ended a verification (nothing more to read).
  bool handle_read_failed(ShellyBluTaskHost &host);

  const char *name() const override { return "multiclick"; }
  bool needs_press_gate() const override { return true; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;

 protected:
  void write_(ShellyBluTaskHost &host);
  void on_write_complete_(ShellyBluTaskHost &host, bool success);

  DeviceInfoTask *info_{nullptr};
  text_sensor::TextSensor *speed_sensor_{nullptr};
  select::Select *select_{nullptr};
  uint8_t speed_{2};  // Default: 300ms (index 2)
  uint8_t desired_{2};
  uint8_t previous_{2};
  bool pending_{false};
  bool verifying_{false};
  uint8_t verify_reads_left_{0};
};

// Reads firmware, JWT, key state, bootloader MAC, multiclick speed, mode flags and status.
class DeviceInfoTask : public ShellyBluTask {
 public:
  DeviceInfoTask(MulticlickTask *multiclick, SwitchSettingTask *buzzer, SwitchSettingTask *beacon)
      : multiclick_(multiclick), buzzer_(buzzer), beacon_(beacon) {}

  void set_multiclick(MulticlickTask *multiclick) { this->multiclick_ = multiclick; }
  void set_buzzer(SwitchSettingTask *buzzer) { this->buzzer_ = buzzer; }
  // The JWT, the BTHome key and the bootloader MAC sit at fixed handles that differ between models; on a model
  // whose layout is not the Button1's they come back as other data (the RC Button 4 returns the text of a token
  // where the bootloader MAC should be). Such a model reads the firmware, the multiclick speed, the mode flags
  // and the status only.
  void set_skip_identity_read(bool skip) { this->skip_identity_read_ = skip; }
  void set_firmware_sensor(text_sensor::TextSensor *s) { this->firmware_sensor_ = s; }
  void set_model_sensor(text_sensor::TextSensor *s) { this->model_sensor_ = s; }
  void set_bootloader_mac_sensor(text_sensor::TextSensor *s) { this->bootloader_mac_sensor_ = s; }
  void set_max_clicks_sensor(text_sensor::TextSensor *s) { this->max_clicks_sensor_ = s; }
  void set_status_sensor(text_sensor::TextSensor *s) { this->status_sensor_ = s; }
  bool has_firmware_sensor() const { return this->firmware_sensor_ != nullptr; }
  bool firmware_read() const { return this->firmware_read_; }

  uint8_t max_clicks() const { return this->max_clicks_; }
  uint8_t status_byte() const { return this->status_byte_; }
  void restore(uint8_t max_clicks, uint8_t status_byte) {
    this->max_clicks_ = max_clicks;
    this->status_byte_ = status_byte;
  }
  void publish_max_clicks() const;

  // A fresh read session (the device info button was pressed).
  void begin_session();
  // The firmware read the device does by itself on a connection that no task asked for.
  void auto_read_firmware(ShellyBluTaskHost &host);

  // For the MulticlickTask, which continues into this chain after its verification.
  void set_host(ShellyBluTaskHost &host) { this->host_ = &host; }
  void read_multiclick_speed();
  void read_mode_flags();

  const char *name() const override { return "device_info"; }
  bool needs_press_gate() const override { return true; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;

  // Public for the static NimBLE read callbacks.
  void on_firmware_version_read(bool success, const uint8_t *data, uint16_t len);
  void on_jwt_part1_read(bool success, const uint8_t *data, uint16_t len);
  void on_jwt_part2_read(bool success, const uint8_t *data, uint16_t len);
  void on_bthome_key_read(bool success, const uint8_t *data, uint16_t len);
  void on_bootloader_mac_read(bool success, const uint8_t *data, uint16_t len);
  void on_mode_flags_read(uint8_t flags);
  void on_mode_flags_unavailable();
  void on_status_unavailable();
  void on_status_read(uint8_t status);

 protected:
  void discover_firmware_version_();
  void read_jwt_part1_();
  void read_jwt_part2_();
  void parse_jwt_();
  void read_bthome_key_();
  void read_bootloader_mac_();
  void on_multiclick_speed_read_(uint8_t speed_index);
  void read_max_clicks_();
  void read_status_();
  void complete_();

  MulticlickTask *multiclick_;
  SwitchSettingTask *buzzer_;
  SwitchSettingTask *beacon_;
  ShellyBluTaskHost *host_{nullptr};

  DeviceInfoReadStep step_{DeviceInfoReadStep::IDLE};
  bool skip_identity_read_{false};
  bool full_session_{false};  // a device info read, as opposed to the firmware read on its own
  bool discovery_started_{false};
  bool connected_{false};  // the link came up during this run (otherwise the device refused us)
  bool firmware_read_{false};
  std::string jwt_part1_;
  std::string jwt_part2_;
  uint8_t bthome_key_[16] = {};
  std::string bootloader_mac_;
  uint8_t max_clicks_{3};  // Max detectable clicks (feature reserved/undocumented)
  uint8_t status_byte_{0};

  // Publishes a text from any thread (the read callbacks run in the NimBLE task). No-op without a sensor.
  void publish_text_(text_sensor::TextSensor *sensor, const std::string &value);

  text_sensor::TextSensor *firmware_sensor_{nullptr};
  text_sensor::TextSensor *model_sensor_{nullptr};
  text_sensor::TextSensor *bootloader_mac_sensor_{nullptr};
  text_sensor::TextSensor *max_clicks_sensor_{nullptr};
  text_sensor::TextSensor *status_sensor_{nullptr};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
