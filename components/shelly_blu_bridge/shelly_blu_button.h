#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/automation.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/time/real_time_clock.h"
#include "shelly_blu_bridge.h"
#include "shelly_blu_bt_home_device.h"
#include "shelly_blu_tasks.h"

#include <cmath>
#include <cstring>

namespace esphome {
namespace shelly_blu_bridge {

// Multiclick speed table (index 0..5 → debounce window in ms). Single source of
// truth shared by the config-write, device-info-read and select-publish paths.
inline constexpr uint16_t MULTICLICK_SPEEDS_MS[] = {800, 550, 300, 150, 90, 55};

// --- Provisioning timing ---
// How long to wait for the physical press between the bond and the passkey write.
inline constexpr uint32_t PROV_PRESS_TIMEOUT_MS = 30000;
// Entering pairing mode means holding the device button for about ten seconds, so this
// window has to cover finding the device and fumbling with it, not just the hold itself.
inline constexpr uint32_t PROV_PAIRING_MODE_TIMEOUT_MS = 120000;
// Activating encryption reboots the device; the key only exists afterwards. The capture
// in SPEC section 8 shows 36 s between the passkey write and a successful key read.
inline constexpr uint32_t PROV_KEY_SETTLE_MS = 15000;
inline constexpr uint32_t PROV_KEY_RETRY_MS = 12000;
inline constexpr uint8_t  PROV_KEY_MAX_ATTEMPTS = 5;
// How long the config flows (buzzer, beacon, multiclick, device info) wait for the
// confirming press. The announcements derive their seconds from this constant instead of
// spelling out "timeout_s=30", which used to drift from the timer it describes.
inline constexpr uint32_t CONFIG_PRESS_TIMEOUT_MS = 30000;
// Nothing in provisioning should outlive this. Every phase has its own, shorter timer; the
// watchdog only catches the cases where the bridge never reconnects at all and a phase
// would otherwise stay set forever.
inline constexpr uint32_t PROV_WATCHDOG_MS = 300000;
// A pairing-mode advertisement younger than this counts as "the device is in pairing mode now".
inline constexpr uint32_t PAIRING_MODE_FRESH_MS = 5000;
// How often a pending user action is repeated while the bridge waits for it. Without this,
// a 30 s wait is indistinguishable from a hang.
inline constexpr uint32_t ACTION_REMINDER_MS = 10000;

// Human-readable names for the phase enums below. Used by the narration and by the
// diagnostics that used to print raw integers.
const char *prov_phase_to_str(uint8_t phase);
const char *config_phase_to_str(uint8_t phase);

// Context struct for the generic BLE characteristic discovery callback.
// Owned by ShellyBluButton as a member; valid for the duration of one discovery call.
//
// Note: deliberately uses a plain function pointer + user_data instead of a
// C++ pointer-to-member-function. On GCC/RISC-V the member-function-pointer
// representation depends on knowing the complete class layout (multiple
// inheritance), and historic versions have produced miscompiles when the MFP
// type is formed against a forward-declared class. The trampoline pattern
// below sidesteps that entirely.
struct BleCharDiscoveryJob {
  const char *uuid_to_match;
  uint16_t   *handle_out;
  void       *user_data;
  void       (*on_complete)(void *user_data, bool found);
};

// ==================== ShellyBluButton ====================
//
// Passive BLE device — receives button events via BTHome advertisements.
// No active BLE connection is needed for normal operation.
//
// Base of every Shelly BLU device that advertises BTHome and can be provisioned (Button1 itself
// is this class; the other models derive from it).
//
// BTHome advertisement objects:
//   0x00 packet_id  — rolling counter (used for deduplication)
//   0x01 battery    — battery level in percent
//   0x3A button     — event type (see ButtonEvent enum)

class ShellyBluButton : public ShellyBluBtHomeDevice {
 public:
  enum class ButtonEvent : uint8_t {
    NONE         = 0x00,
    PRESS        = 0x01,  // single press
    DOUBLE_PRESS = 0x02,
    TRIPLE_PRESS = 0x03,
    LONG_PRESS   = 0x04,
    LONG_DOUBLE_PRESS = 0x05,  // only on the multi-button models, which dispatch per button themselves
    LONG_TRIPLE_PRESS = 0x06,
    HOLD         = 0x80,  // firmware >= 1.0.20
    HOLD_LEGACY  = 0xFE,  // firmware <  1.0.20
  };

  // Provisioning phases:
  //  BOND:          Connect + bond with MITM (Passkey Entry). The BLE SMP passkey equals the
  //                 device's current BTHome passkey: 526527 on a factory device, or whatever
  //                 bthome_passkey was last written to the device.
  //  WRITE_PASSKEY: Reconnect encrypted, write BTHome passkey to activate AES encryption.
  //  READ_KEY:      Reconnect WITHOUT encryption, read the newly generated BTHome AES key.
  //  KEY_ROTATION_1/RECONNECT/KEY_ROTATION_2/READ_KEY_FINAL are used by Button Tough variant.
  enum class ProvPhase : uint8_t { NONE, BOND, WRITE_PASSKEY, READ_KEY, KEY_ROTATION_1, RECONNECT, KEY_ROTATION_2, READ_KEY_FINAL };

  // Configuration phases (runtime config flow):
  //  MULTICLICK:    Connect, write multiclick speed (0-5), verify/readback (best effort), disconnect.
  //  BUZZER:        Connect (no bond/enc), write buzzer enable (0x00/0x01), disconnect.
  //  BEACON:        Connect (no bond/enc), write beacon mode (0x00/0x01), disconnect.
  //  LOCATE:        Connect immediately (no button press), write locate trigger (0x01), disconnect.
  //                 REQUIRES: Beacon Mode must be enabled first!
  //  SYNC_TIME:     Connect immediately (no button press), write device time (Unix timestamp), disconnect.
  //  READ_DEVICE_INFO: Connect immediately, read firmware + JWT + config states, update sensors, disconnect.
  //  DEVICE_SETTINGS: Model-specific settings session (SBHT-203C offsets). The device class
  //                 does the work in on_device_settings_connected_() on an encrypted link.
  enum class ButtonConfigPhase : uint8_t { NONE, MULTICLICK, BUZZER, BEACON, LOCATE, SYNC_TIME, READ_DEVICE_INFO, FACTORY_RESET, BTHOME_SAMPLE, DEVICE_SETTINGS };

  // Device Info read steps (multi-read state machine for READ_DEVICE_INFO phase)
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

  void setup()       override;
  void loop()        override {}
  // Prints where this device's key and bond PIN come from, so a pairing problem can be told apart from a
  // lost key at the first look at the log. Never prints a key or a PIN.
  void dump_config() override;

  // Passive during normal operation; active only while provisioning or configuring.
  // While waiting for the physical press between bond and passkey write, stay passive —
  // otherwise the bridge reconnects on the very next advertisement and the gate below
  // never has a chance to hold.
  bool needs_connection()  const override {
    if (waiting_for_prov_press_) return false;
    // Outside pairing mode the device accepts the connection and drops it again within
    // ~100 ms (status 19), so connecting before the flag shows up only burns the bond.
    if (waiting_for_pairing_mode_) return false;
    // Hold off the key read until the device has had time to reboot and generate it.
    if (read_key_not_before_ms_ != 0 && (int32_t) (millis() - read_key_not_before_ms_) < 0)
      return false;
    return prov_phase_ != ProvPhase::NONE || config_phase_ != ButtonConfigPhase::NONE;
  }
  bool needs_rpc_channel() const override { return false; }
  // Phase 1 needs encryption (MITM bond). Phases 2-3 don't (we already authenticated via passkey write).
  // Config phases (multiclick): Per Shelly API docs, multiclick config may require "Write bonded".
  // IMPORTANT: We return false here to let the BUTTON initiate encryption instead of ESP32.
  // Why: When ESP32 calls ble_gap_security_initiate(), we get rc=2 (already in progress) race condition.
  //      Button automatically initiates encryption when it detects a bonded MAC address.
  //      By waiting passively, Event 27 arrives and encryption succeeds.
  bool needs_encryption() const override { 
    // Multiclick config & Device info read: Let button initiate encryption (passive mode)
    // This avoids rc=2 race condition and allows encryption to complete naturally
    // We wait 1-2s in on_connected() to let button start encryption, then check status
    if (config_phase_ == ButtonConfigPhase::MULTICLICK) return false;
    // device_info uses PASSIVE encryption (device initiates it, we just wait + verify in
    // device_info_wait). Active ble_gap_security_initiate races (rc=2) and times out on
    // Shelly BLU. require_encryption_for_device_info_() still gates the read.
    if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) return false;

    return prov_phase_ == ProvPhase::BOND;
  }

  bool is_bonding() const override { return prov_phase_ == ProvPhase::BOND; }

  void on_bthome_data(const BtHomeData &data)  override;
  void on_shelly_adv_flags(uint16_t flags)      override;
  void on_connected()                           override;
  void on_disconnected()                        override;
  bool on_status_19_disconnect()                override;

  // --- Provisioning ---
  // set_passkey(): 0-999999, written to the device to activate BTHome encryption.
  // The device then generates a new AES key which is read back automatically.
  void set_passkey(uint32_t p) { passkey_ = p; }
  // set_ble_passkey(): override the BLE SMP passkey used during the BOND phase.
  // Normally you do NOT need this — the BLE passkey equals the BTHome passkey on Shelly
  // devices (526527 factory default, or whatever bthome_passkey is set to after provisioning).
  // Only set this if your device uses a different passkey for BLE bonding.
  void set_ble_passkey(uint32_t p) { ble_passkey_ = p; }
  // BLE passkey = bthome_passkey unless overridden via set_ble_passkey().
  // Which PIN the device expects for a new bond, most specific source first:
  //   1. ble_passkey spelled out in the YAML — the escape hatch when the remembered value
  //      has gone stale (device reset by hand, passkey re-issued through the Shelly app)
  //   2. the passkey provisioning last wrote, restored from flash
  //   3. the model's factory default
  // Only reached when the peer actually asks for Passkey Entry; a factory-fresh device
  // bonds Just Works and never gets here.
  uint32_t get_ble_passkey() const override {
    if (ble_passkey_pinned_ && ble_passkey_ != 0)
      return ble_passkey_;
    if (remembered_passkey_ != 0)
      return remembered_passkey_;
    return ble_passkey_ != 0 ? ble_passkey_ : passkey_;
  }
  // Names the source for the log, so a failed bond says which value was tried and why.
  const char *ble_passkey_source() const override {
    if (ble_passkey_pinned_ && ble_passkey_ != 0)
      return "yaml";
    if (remembered_passkey_ != 0)
      return "last provisioning";
    return "factory default";
  }
  // Set from to_code only when the YAML really names ble_passkey; the schema default alone
  // is indistinguishable from an explicit setting at runtime.
  void set_ble_passkey_pinned(bool pinned) { ble_passkey_pinned_ = pinned; }
  // Trigger provisioning (call once while device is in pairing mode: hold button >10s).
  void start_provisioning() override;

  // --- Encryption ---
  // Optional: provide the 16-byte AES-128 key (as 32-char hex string) from the
  // Shelly app to receive encrypted BTHome advertisements.
  void set_encryption_key(const std::string &hex_key);
  const uint8_t *get_encryption_key() const override {
    return has_encryption_key_ ? encryption_key_ : nullptr;
  }

  // --- Multiclick Speed Configuration ---
  // Set multiclick speed (0-5): [800, 550, 300, 150, 90, 55] ms.
  // Triggers BLE connection to write the speed. User must press button to confirm.
  void set_multiclick_speed(uint8_t speed);
  // Cycle through speeds 0→1→2→3→4→5→0.
  void cycle_multiclick_speed();
  // Get current multiclick speed (0-5).
  uint8_t get_multiclick_speed() const { return multiclick_speed_; }
  // Get multiclick delay in milliseconds for current speed.
  uint16_t get_multiclick_delay_ms() const;

  // --- Bindkey ---
  // Writes the key this device is decoded with (from flash or the YAML) to the log, in full. No
  // connection to the device is made, so it works for every model that has a key.
  void log_encryption_key();
  // Write multiclick config to GATT (called after service discovery)
  void write_multiclick_speed();

  // --- Buzzer Configuration ---
  // Enable/disable button buzzer (beep on press).
  // Triggers BLE connection to write the config. User must press button to confirm.
  void set_buzzer_enabled(bool enabled);
  bool get_buzzer_enabled() const { return buzzer_enabled_; }
  // Write buzzer config to GATT (called after service discovery)
  void write_buzzer_config();

  // --- Beacon Mode Configuration ---
  // Enable/disable beacon mode (required for locate/find function).
  // Triggers BLE connection to write the config. User must press button to confirm.
  void set_beacon_enabled(bool enabled);
  bool get_beacon_enabled() const { return beacon_enabled_; }
  // Write beacon config to GATT (called after service discovery)
  void write_beacon_config();

  // --- Locate/Find Button ---
  // Trigger locate: button will beep + LED blink for ~30 seconds.
  // Connects immediately (no button press required).
  // PREREQUISITE: Beacon Mode must be enabled first!
  void trigger_locate();

  // --- Time Synchronization ---
  // Synchronize button's internal clock with ESP32 time (via ESPHome time component).
  // Connects immediately (no button press required).
  // PREREQUISITE: time_id must be configured in YAML.
  void trigger_time_sync();
  // Write device time to GATT (called after service discovery)
  void write_time_sync();

  // --- Device Info Read ---
  // Read firmware version + JWT + config states from device.
  // Connects immediately (no button press required).
  // Virtual: the fixed handles this reads are the Button1 layout. A model whose GATT table differs (the
  // Wall Switch 4) replaces it with a session that reads by UUID.
  virtual void trigger_device_info_read();

  // --- Factory Reset ---
  // Write the factory-reset characteristic. Device resets and disconnects with an
  // expected Status 19. Connects immediately (no button press required). DESTRUCTIVE.
  void trigger_factory_reset();

  // --- BTHome Sample Read ---
  // Read the latest raw BTHome advertisement payload from the device and publish it
  // (hex) to the bthome_sample text sensor. Connects immediately.
  void trigger_bthome_sample_read();

  // --- Entity registration ---
  void set_battery_sensor(sensor::Sensor *s) { battery_sensor_ = s; }
  void set_firmware_version_sensor(text_sensor::TextSensor *s) { firmware_version_sensor_ = s; }
  void set_model_number_sensor(text_sensor::TextSensor *s) { model_number_sensor_ = s; }
  void set_bootloader_mac_sensor(text_sensor::TextSensor *s) { bootloader_mac_sensor_ = s; }
  void set_multiclick_speed_sensor(text_sensor::TextSensor *s) { multiclick_speed_sensor_ = s; }
  void set_multiclick_select_entity(select::Select *s) { multiclick_select_entity_ = s; }
  void set_max_clicks_sensor(text_sensor::TextSensor *s) { max_clicks_sensor_ = s; }
  void set_status_sensor(text_sensor::TextSensor *s) { status_sensor_ = s; }
  // Mirrors the provisioning/config flow so it can be followed in Home Assistant instead
  // of in the log. Distinct from status_sensor_, which carries the device's own BLE status
  // byte and is only written at the end of a device-info read.
  void set_provisioning_status_sensor(text_sensor::TextSensor *s) { prov_status_sensor_ = s; }
  void set_time_component(time::RealTimeClock *time_comp) { time_comp_ = time_comp; }
  void set_buzzer_switch_entity(switch_::Switch *s) { buzzer_switch_entity_ = s; }
  void set_beacon_switch_entity(switch_::Switch *s) { beacon_switch_entity_ = s; }
  void set_bthome_sample_sensor(text_sensor::TextSensor *s) { sample_read_task_.set_sensor(s); }

  // --- Per-event callbacks (add multiple via YAML automations) ---
  void add_on_press_callback(std::function<void()> &&cb)         { press_cb_.add(std::move(cb)); }
  void add_on_double_press_callback(std::function<void()> &&cb)  { double_press_cb_.add(std::move(cb)); }
  void add_on_triple_press_callback(std::function<void()> &&cb)  { triple_press_cb_.add(std::move(cb)); }
  void add_on_long_press_callback(std::function<void()> &&cb)    { long_press_cb_.add(std::move(cb)); }
  void add_on_hold_callback(std::function<void()> &&cb)          { hold_cb_.add(std::move(cb)); }

  // Fires once at the end of every provisioning run, true for success and false for any
  // abort. finish_provisioning_() and abort_provisioning_() are the only two places a run
  // can end, so this cannot miss a path.
  //
  // Templated on purpose: build_callback_automation hands in a pointer-sized forwarder
  // struct, and an std::function parameter would push it onto the heap (AGENTS.md).
  template<typename F> void add_on_pairing_finished_callback(F &&cb) {
    pairing_finished_cb_.add(std::forward<F>(cb));
  }

// --- State ---
  float   get_battery()        const { return battery_; }
  uint8_t get_last_event_raw() const { return last_event_; }
  static const char *event_to_str(uint8_t event);

  // Characteristic UUIDs in NimBLE little-endian byte order (public for callback access)
  // Passkey:        0ffb7104-860c-49ae-8989-1f946d5f6c03
  // Encryption Key: eb0fb41b-af4b-4724-a6f9-974f55aba81a
  // Multiclick:     35c8a5e2-1cac-4b03-8386-eb6846a1776e
  // Buzzer Enable:  dd78bf35-7680-484e-ad86-1bc1e7738e14
  // Beacon Mode:    cb9e957e-952d-4761-a7e1-4416494a5bfa
  // Locate Trigger: 5b026510-4088-c297-46d8-be6c736a087b
  // Device Time:    d56a3410-115e-41d1-945b-3a7f189966a1
  // Firmware Ver:   00002a26-0000-1000-8000-00805f9b34fb (Standard BLE Device Info Service)
  static const uint8_t UUID_PASSKEY_LE[16];
  static const uint8_t UUID_ENC_KEY_LE[16];
  static const uint8_t UUID_MULTICLICK_SPEED_LE[16];
  static const uint8_t UUID_BUZZER_ENABLE_LE[16];
  static const uint8_t UUID_BEACON_MODE_LE[16];
  static const uint8_t UUID_DEVICE_TIME_LE[16];

  // Factory Reset:  b0a7e40f-2b87-49db-801c-eb3686a24bdb
  // BTHome Sample:  d52246df-98ac-4d21-be1b-70d5f66a5ddb

  // Public for callback access
  void on_multiclick_write_complete(bool success);

  void on_buzzer_discovery_complete(bool found);
  void on_buzzer_write_complete(bool success);

  void on_beacon_discovery_complete(bool found);
  void on_beacon_write_complete(bool success);

  void on_time_discovery_complete(bool found);
  void on_time_write_complete(bool success);

  void on_firmware_version_read(bool success, const uint8_t *data, uint16_t len);

  // Device info read callbacks (must be public for static C callbacks)
  void on_jwt_part1_read(bool success, const uint8_t *data, uint16_t len);
  void on_jwt_part2_read(bool success, const uint8_t *data, uint16_t len);
  void on_bthome_key_read(bool success, const uint8_t *data, uint16_t len);
  void on_bootloader_mac_read(bool success, const uint8_t *data, uint16_t len);
  void on_multiclick_speed_read(uint8_t speed_index);
  void on_mode_flags_read(uint8_t flags);
  void on_status_read(uint8_t status);

 private:
  void save_key_to_flash_();
  void discover_characteristic_(const char *uuid, uint16_t *handle_out,
                                uint16_t start_handle, uint16_t end_handle,
                                void (*on_complete)(void *user_data, bool found),
                                void *user_data);
  void discover_buzzer_characteristic();
  void discover_beacon_characteristic();
  void discover_time_characteristic();
  void discover_firmware_version();

  // Locate, factory reset and BTHome sample run as tasks (shelly_blu_tasks.h). config_phase_ still
  // carries their old phase while they run, so the checks that look at it keep working until every
  // flow has moved.
  bool start_task_(ShellyBluTask *task, ButtonConfigPhase phase);
  FactoryResetTask factory_reset_task_;
  SampleReadTask sample_read_task_;
  LocateTask locate_task_;

  // Device info read methods (multi-step)
  void read_jwt_part1();
  void read_jwt_part2();
  void parse_jwt();
  void read_bthome_key();
  void read_bootloader_mac();
  void read_multiclick_speed();      // Read via UUID 35c8...
  void read_mode_flags();            // Direct read handle 0x002B
  void read_max_clicks();            // Currently skipped (reserved/undocumented)
  void read_status();                // Direct read handle 0x001F
  void device_info_complete();
  void save_state_cache_();
  void load_state_cache_();
  void publish_cached_settings_();
  void restore_switch_entities_();
  void publish_multiclick_entities_();
  void publish_max_clicks_entities_();

  float   battery_        = NAN;
  uint8_t last_packet_id_ = 0;
  uint32_t mic_failure_count_ = 0;  // frames that failed verification; the models with a counter sensor keep their own
  bool    has_last_packet_id_ = false;  // a flag, not a sentinel: 0xFF is a valid packet id
  uint8_t last_event_     = 0x00;

  // --- Encryption ---
  bool    has_encryption_key_ = false;
  bool    key_from_flash_     = false;  // loaded from NVS or read during pairing, as opposed to the YAML
  uint8_t encryption_key_[16] = {};

  // --- Provisioning ---
  ProvPhase           prov_phase_  = ProvPhase::NONE;
  uint32_t            passkey_     = 123456;
  uint32_t            ble_passkey_ = 0;
  bool                ble_passkey_pinned_ = false;
  // Restored from flash in load_state_cache_(); 0 means "never provisioned by us".
  uint32_t            remembered_passkey_ = 0;
  // Gate between the bond and the passkey write. Some models (SBDW-002C) only accept the
  // passkey after the user has pressed the device button; others provision without it, so
  // a fallback timer connects anyway when no button activity shows up.
  bool                waiting_for_prov_press_    = false;
  uint32_t            prov_press_wait_started_ms_ = 0;
  // Gate before the bond. The device only holds a connection while it advertises
  // pairing mode (Allterco manufacturer data, flags bit 4).
  bool                waiting_for_pairing_mode_   = false;
  uint32_t            pairing_mode_wait_started_ms_ = 0;
  bool                saw_pairing_mode_           = false;
  // millis() of the last advertisement that carried the pairing-mode flag, 0 = never. Written from
  // the BLE callback, read when provisioning starts: a run that starts while the device is already
  // in pairing mode (global pair button, device first) must not tell the user to hold the button.
  volatile uint32_t   pairing_mode_seen_ms_       = 0;
  // Whole-run deadline (start + PROV_WATCHDOG_MS), so a waiting banner can say how long is left.
  uint32_t            prov_deadline_ms_           = 0;
  uint32_t prov_time_left_ms_() const {
    const int32_t left = (int32_t) (prov_deadline_ms_ - millis());
    return left > 0 ? (uint32_t) left : 0;
  }
  // Whether the Allterco manufacturer data has ever been parsed for this device. Without
  // it "pairing mode not seen" is ambiguous: flag clear, or flags never received at all.
  bool                saw_shelly_mfg_data_        = false;
  // Reading the key back right after the passkey write returns all zeros: the device
  // reboots to activate encryption and only generates the key afterwards (SPEC section 6
  // and 8). Counts how often the read has come back zeroed.
  uint8_t             read_key_attempts_ = 0;
  uint32_t            read_key_not_before_ms_ = 0;
  // --- Narration state ---
  // The pending user action, repeated by the reminder interval until it arrives.
  const char *        pending_action_short_   = nullptr;
  uint32_t            pending_action_until_ms_ = 0;
  uint8_t             pending_action_step_    = 0;
  ESPPreferenceObject pref_;
  ESPPreferenceObject state_pref_;

  // --- Configuration ---
  ButtonConfigPhase   config_phase_     = ButtonConfigPhase::NONE;
  uint8_t             multiclick_speed_ = 2;  // Default: 300ms (index 2)
  bool                buzzer_enabled_   = true;   // Default: ON (Shelly default)
  bool                beacon_enabled_   = false;  // Default: OFF (must be enabled for locate)
  bool                waiting_for_button_press_ = false;  // Waiting for physical button press to trigger config
  bool                config_discovery_started_ = false;  // Track if we've started service discovery for config
  bool                firmware_version_read_    = false;  // Track if we've already read firmware version
  bool                pending_buzzer_write_ = false;
  bool                pending_beacon_write_ = false;
  bool                pending_multiclick_write_ = false;
  bool                verify_multiclick_after_write_ = false;
  uint8_t             multiclick_verify_reads_remaining_ = 0;
  bool                desired_buzzer_enabled_ = true;
  bool                desired_beacon_enabled_ = false;
  uint8_t             desired_multiclick_speed_ = 2;
  uint8_t             previous_multiclick_speed_ = 2;
  uint16_t            buzzer_char_handle_     = 0x002B;  // Buzzer characteristic handle (dd78bf35...)
  uint16_t            beacon_char_handle_     = 0x001F;  // Beacon characteristic handle (cb9e957e...)
  uint16_t            time_char_handle_       = 0;  // Discovered handle for device time characteristic
  
  // --- Device Info Read (multi-step state machine) ---
  DeviceInfoReadStep  device_info_step_ = DeviceInfoReadStep::IDLE;
  std::string         jwt_part1_;         // JWT Part 1 from handle 0x0023
  std::string         jwt_part2_;         // JWT Part 2 from handle 0x0025
  uint8_t             bthome_key_[16] = {};  // BTHome encryption key from handle 0x0027
  std::string         bootloader_mac_;    // Bootloader MAC from handle 0x0021
  uint8_t             max_clicks_ = 3;    // Max detectable clicks (feature reserved/undocumented)
  uint8_t             status_byte_ = 0;   // Status byte from handle 0x001F

  sensor::Sensor *battery_sensor_ = nullptr;
  text_sensor::TextSensor *firmware_version_sensor_ = nullptr;
  text_sensor::TextSensor *model_number_sensor_ = nullptr;      // Model from JWT
  text_sensor::TextSensor *bootloader_mac_sensor_ = nullptr;    // Bootloader MAC
  text_sensor::TextSensor *multiclick_speed_sensor_ = nullptr;  // Multiclick speed display
  select::Select *multiclick_select_entity_ = nullptr;
  text_sensor::TextSensor *max_clicks_sensor_ = nullptr;        // Max clicks (3 or 5)
  text_sensor::TextSensor *status_sensor_ = nullptr;            // Status byte
  switch_::Switch *buzzer_switch_entity_ = nullptr;
  switch_::Switch *beacon_switch_entity_ = nullptr;
  text_sensor::TextSensor *prov_status_sensor_ = nullptr;    // Provisioning/config flow
  time::RealTimeClock *time_comp_ = nullptr;  // ESPHome time component for time sync

  BleCharDiscoveryJob disc_job_ = {};

  CallbackManager<void()> press_cb_;
  CallbackManager<void()> double_press_cb_;
  // Lazy: most devices never define the trigger, and this costs 4 bytes instead of 12
  // while nothing is registered.
  LazyCallbackManager<void(bool)> pairing_finished_cb_;
  CallbackManager<void()> triple_press_cb_;
  CallbackManager<void()> long_press_cb_;
  CallbackManager<void()> hold_cb_;

 protected:
  // ShellyBluTaskHost: ending a task also clears the phase the task ran under.
  void task_done(ShellyBluTask *task, bool ok) override;
  void task_finish(ShellyBluTask *task, const char *result) override;
  // True on the models that log and dispatch every button event themselves (one line per button), so the
  // base does not log the same event a second time.
  virtual bool dispatches_per_button_events_() const { return false; }
  virtual bool require_encryption_for_device_info_() const { return false; }
  // Some models apply the BTHome passkey but never send a Write Response on the
  // passkey characteristic (a Write Request then times out). Such devices override
  // this to true so provisioning writes it via Write-Without-Response.
  virtual bool passkey_write_without_response_() const { return false; }
  // Some models split provisioning into two steps and only accept the BTHome passkey
  // after the user has pressed the device button (SBDW-002C). Those override this to
  // true; everyone else keeps provisioning in one uninterrupted run, as before.
  virtual bool prov_requires_button_press_() const { return false; }
  // After the passkey write the device reboots, and the bridge then reads the key. Models that send
  // only while their button is pressed are reached through the advertisement that press causes, so
  // the default is to wait for it. A model that cannot be relied on to advertise (SBDW-002C, which
  // sends nothing while idle) overrides this to true and gets a timer-driven connect attempt instead.
  virtual bool read_key_kick_connect_() const { return false; }
  bool is_waiting_for_prov_press_() const { return waiting_for_prov_press_; }
  // Models that refuse connections outside pairing mode (SBDW-002C) override this to
  // true; provisioning then waits for the pairing-mode flag before it connects at all.
  virtual bool prov_requires_pairing_mode_() const { return false; }
  // The SBRC-005B never advertises encrypted BTHome, even after a full provisioning run
  // with the official app (49/49 frames with device_info=0x44). On such a model a
  // persistently zero key is the expected outcome, not a configuration mistake, and the
  // generic "your passkey must differ" advice would send the user down a dead end.
  virtual bool supports_encrypted_bthome_() const { return true; }
  // True while provisioning is parked waiting for the user, before any connection of its
  // own has been made. A disconnect arriving in that window belongs to something else and
  // must not be mistaken for a failed bond — doing so used to tear down the gate and leave
  // the flow stuck with no timer. Models with their own gate widen this.
  virtual bool prov_gate_active_() const { return waiting_for_pairing_mode_; }
  void cancel_pairing_mode_wait_();
  // The model-specific wording of the very first step. Returns the headline shown in the
  // banner (e.g. "HOLD THE BUTTON ON THE DEVICE NOW") plus up to two explanatory lines.
  // Models override this instead of the whole start_provisioning().
  virtual void announce_provisioning_instructions_();

  // ---- User-facing narration -------------------------------------------------------
  //
  // Everything here is addressed at a human and goes through announce_*, which hands the
  // line to the main loop. That matters for more than tidiness: ESPHome tags every log
  // line emitted from a non-main FreeRTOS task with the task name in bold red, and these
  // messages are produced inside NimBLE GAP callbacks. Deferring them drops the
  // "[nimble_host]" marker, so red is left to mean "act now" or "aborted".
  //
  // Diagnostics (state:, timing:, ble:) are deliberately NOT routed through here — for
  // those the originating task is useful information.

  // How many steps this model's provisioning has. Base: bond, passkey, key read, plus the
  // pairing-mode wait when the model needs one. Tough adds its key-rotation phases.
  virtual uint8_t prov_step_total_() const;

  // One INFO line: "prov: step=2/4 bond    <detail>". detail may be nullptr.
  void announce_prov_step_(uint8_t step, const char *detail);

  // The banner. headline goes out at ERROR so it is red and unmissable; the frame and the
  // explanation stay at WARN so a single pending action does not flood error filters.
  // line1/line2 may be nullptr. Arms the reminder interval until the action arrives.
  void announce_action_(const char *headline, const char *short_headline, const char *line1,
                        const char *line2, uint32_t timeout_ms, uint8_t step);
  // Called by the reminder interval and when the action arrives.
  void action_done_(const char *what);
  void cancel_action_reminder_();

  // Terminal paths. Each cancels every timer, clears every waiting flag, resets the phase
  // and emits exactly one verdict, so "did it stop?" is never a guess.
  void abort_provisioning_(const char *reason, const char *hint);
  void finish_provisioning_();
  // Announces the confirming press AND arms the timeout. Buzzer and beacon used to
  // announce one without ever arming the other, so ignoring the prompt hung the component
  // in a "busy" state that nothing ever cleared.
  void request_config_press_(const char *what_for);
  void abort_config_(const char *reason, const char *hint);
  void finish_config_(const char *result);
  void cancel_all_prov_timers_();
  void publish_prov_status_(const char *status);

  // The deferred-announcement queue. Every record holds only static string literals plus
  // small integers, so moving a message to the main loop costs no allocation; anything
  // variable (the key, the attempt count) is read from members when the line is printed.
  // A ring rather than a single slot because a step and its banner are queued back to
  // back and would otherwise overwrite each other before the loop runs.
  enum class AnnounceKind : uint8_t { STEP, BANNER, REMINDER, ABORT, CONFIG_ABORT, DONE, CONFIG_DONE, HINT };
  struct AnnounceMsg {
    const char  *a    = nullptr;  // step label / headline / reason
    const char  *b    = nullptr;  // detail / first explanation line / hint
    const char  *c    = nullptr;  // second explanation line
    uint16_t     num  = 0;        // seconds remaining, or an attempt count
    uint8_t      step = 0;
    AnnounceKind kind = AnnounceKind::STEP;
  };
  static constexpr uint8_t ANNOUNCE_QUEUE_LEN = 8;
  // Written by the BLE callbacks as well as by loop(), read by flush_announcements_() in loop().
  Mutex       announce_mutex_;
  AnnounceMsg announce_queue_[ANNOUNCE_QUEUE_LEN];
  uint8_t     announce_head_  = 0;
  uint8_t     announce_count_ = 0;
  void queue_announce_(const AnnounceMsg &msg);
  void flush_announcements_();
  void schedule_read_key_(uint32_t delay_ms);
  void cancel_read_key_retry_();
  ProvPhase get_prov_phase_() const { return prov_phase_; }
  ButtonConfigPhase get_config_phase_() const { return config_phase_; }
  void set_config_phase_(ButtonConfigPhase p) { config_phase_ = p; }
  // DEVICE_SETTINGS hooks. on_connected: the link is up and encrypted (if the model asks for it);
  // a model that starts such a session must override it, do the work and disconnect when done.
  // ended: called once per session, on the disconnect that closes it (connected=true) or when the
  // press wait times out without any connection (connected=false); the place to roll back
  // optimistic entity state.
  virtual void on_device_settings_connected_() {}
  virtual void on_device_settings_ended_(bool connected) {}
  void set_prov_phase_(ProvPhase p) { prov_phase_ = p; }
  uint32_t get_passkey_() const { return passkey_; }
  uint32_t get_ble_passkey_override_() const {
    return (ble_passkey_pinned_ && ble_passkey_ != 0) ? ble_passkey_ : 0;
  }
  uint32_t get_remembered_passkey_() const { return remembered_passkey_; }
  void remember_passkey_(uint32_t passkey);
  // For a model that replaces start_provisioning(): sets the end of the whole-run window that the banners
  // count down to. Without it the reminder interval sees 0 s left and stops at once.
  void arm_prov_deadline_() { prov_deadline_ms_ = millis() + PROV_WATCHDOG_MS; }
  bool is_waiting_for_button_press_() const { return waiting_for_button_press_; }
  void save_key_to_flash_protected_() { save_key_to_flash_(); }
  void set_encryption_key_raw_(const uint8_t *key16) {
    memcpy(encryption_key_, key16, 16);
    has_encryption_key_ = true;
  }
};

// ==================== UI-Wrapper Macros ====================
// Macros generate concrete button/switch wrapper classes that delegate to a
// device method. Macros are used instead of templates to avoid member-function-
// pointer ABI edge-cases on ESP32-C5 (RISC-V) during C++ static initialization.

// Button wrapper for ShellyBluButton actions — thin alias over the generic
// SHELLY_BLU_DEVICE_ACTION_BUTTON (defined in shelly_blu_bridge.h).
#define SHELLY_BLU_ACTION_BUTTON(NAME, METHOD) \
  SHELLY_BLU_DEVICE_ACTION_BUTTON(NAME, ShellyBluButton, METHOD)

#define SHELLY_BLU_ACTION_SWITCH(NAME, METHOD)                              \
  class NAME : public switch_::Switch, public Component {                   \
   public:                                                                  \
    void dump_config() override {}                                          \
    void set_button_device(ShellyBluButton *device) { device_ = device; }   \
   protected:                                                               \
    void write_state(bool state) override { if (device_) device_->METHOD(state); } \
    ShellyBluButton *device_ = nullptr;                                     \
  };

// ==================== Provisioning Button ====================
// Press in Home Assistant to start the one-time BLE provisioning sequence
// (button must be in pairing mode: hold physical button > 10 s).
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonProvisioningButton, start_provisioning)

// ==================== Bindkey Log Button ====================
// Press to write the stored encryption key to the log (see ShellyBluButton::log_encryption_key).
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonLogKeyButton, log_encryption_key)

// ==================== Multiclick Speed Button ====================
// Press in Home Assistant to cycle through multiclick speeds (0→1→2→3→4→5→0).
// Speeds: [800, 550, 300, 150, 90, 55] ms.
// User must press physical button to confirm after write.
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonMulticlickButton, cycle_multiclick_speed)

class ShellyBluButtonMulticlickSelect : public select::Select, public Component {
 public:
  void dump_config() override {}
  void set_button_device(ShellyBluButton *device) { device_ = device; }

 protected:
  void control(const std::string &value) override;
  ShellyBluButton *device_ = nullptr;
};

// ==================== Buzzer Switch ====================
// Toggle in Home Assistant to enable/disable button buzzer (beep on press).
// User must press physical button to confirm after write.
SHELLY_BLU_ACTION_SWITCH(ShellyBluButtonBuzzerSwitch, set_buzzer_enabled)

// ==================== Beacon Mode Switch ====================
// Toggle in Home Assistant to enable/disable beacon mode.
// Beacon Mode must be ON for the locate/find function to work!
// User must press physical button to confirm after write.
SHELLY_BLU_ACTION_SWITCH(ShellyBluButtonBeaconSwitch, set_beacon_enabled)

// ==================== Locate Button ====================
// Press in Home Assistant to trigger locate: button beeps + LED blinks for ~30 seconds.
// PREREQUISITE: Beacon Mode must be enabled first!
// Connects immediately (no physical button press required).
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonLocateButton, trigger_locate)

// ==================== Time Sync Button ====================
// Press in Home Assistant to synchronize button's internal clock with ESP32 time.
// PREREQUISITE: time_id must be configured in YAML.
// Connects immediately (no physical button press required).
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonTimeSyncButton, trigger_time_sync)

// ==================== Device Info Read Button ====================
// Press in Home Assistant to read firmware version from Device Information Service.
// PREREQUISITE: firmware_version sensor must be configured in YAML.
// Connects immediately (no physical button press required).
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonDeviceInfoButton, trigger_device_info_read)

// ==================== Factory Reset Button ====================
// Press in Home Assistant to factory-reset the device (DESTRUCTIVE).
// Device resets and disconnects with an expected Status 19.
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonFactoryResetButton, trigger_factory_reset)

// ==================== BTHome Sample Read Button ====================
// Press in Home Assistant to read the latest raw BTHome payload and publish it
// (hex) to the bthome_sample text sensor.
SHELLY_BLU_ACTION_BUTTON(ShellyBluButtonBTHomeSampleButton, trigger_bthome_sample_read)

// ==================== Automation Trigger classes ====================
// Each trigger subscribes to the corresponding callback in its constructor.
// ESPHome's Python binding instantiates these with the button as argument.

class ShellyBluButtonPressTrigger : public Trigger<> {
 public:
  explicit ShellyBluButtonPressTrigger(ShellyBluButton *b) {
    b->add_on_press_callback([this]() { this->trigger(); });
  }
};

class ShellyBluButtonDoublePressTrigger : public Trigger<> {
 public:
  explicit ShellyBluButtonDoublePressTrigger(ShellyBluButton *b) {
    b->add_on_double_press_callback([this]() { this->trigger(); });
  }
};

class ShellyBluButtonTriplePressTrigger : public Trigger<> {
 public:
  explicit ShellyBluButtonTriplePressTrigger(ShellyBluButton *b) {
    b->add_on_triple_press_callback([this]() { this->trigger(); });
  }
};

class ShellyBluButtonLongPressTrigger : public Trigger<> {
 public:
  explicit ShellyBluButtonLongPressTrigger(ShellyBluButton *b) {
    b->add_on_long_press_callback([this]() { this->trigger(); });
  }
};

class ShellyBluButtonHoldTrigger : public Trigger<> {
 public:
  explicit ShellyBluButtonHoldTrigger(ShellyBluButton *b) {
    b->add_on_hold_callback([this]() { this->trigger(); });
  }
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
