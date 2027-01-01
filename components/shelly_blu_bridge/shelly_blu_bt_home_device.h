#pragma once

// Base of every Shelly BLU device that advertises BTHome and can be provisioned: the key, the passkeys,
// the provisioning run, the narration, the press gate for config requests, the task runner and the
// persistent state. The Button1 features (multiclick, buzzer, beacon, locate, time sync, device info,
// button events) are in ShellyBluButton (shelly_blu_button.h).

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/automation.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/switch/switch.h"
#include "button_state_cache.h"
#include "shelly_blu_bridge.h"
#include "shelly_blu_info_tasks.h"
#include "shelly_blu_switch_tasks.h"
#include "shelly_blu_device.h"
#include "shelly_blu_provisioning_task.h"
#include "shelly_blu_task.h"
#include "shelly_blu_basic_tasks.h"

#include <cmath>
#include <cstring>

namespace esphome {
namespace shelly_blu_bridge {

// How long the config flows (buzzer, beacon, multiclick, device info) wait for the
// confirming press. The announcements derive their seconds from this constant instead of
// spelling out "timeout_s=30", which used to drift from the timer it describes.
inline constexpr uint32_t CONFIG_PRESS_TIMEOUT_MS = 30000;
// The same for a model that connects without a press (ProvisioningProfile::press_gate_blocks_connect = false): the
// H&T only becomes connectable when it advertises, once a minute, so the wait has to outlast one beacon interval.
// With 30 s the request ran out before the device had a chance to show up.
inline constexpr uint32_t CONFIG_PRESS_TIMEOUT_SOFT_GATE_MS = 75000;
// How long a config task may keep its link before it is given up (the longest ones, the device info read and the
// H&T offsets, take about ten seconds).
inline constexpr uint32_t CONFIG_SESSION_TIMEOUT_MS = 45000;
// How often a pending user action is repeated while the bridge waits for it. Without this,
// a 30 s wait is indistinguishable from a hang.
inline constexpr uint32_t ACTION_REMINDER_MS = 10000;

// Human-readable names for the phase enums below. Used by the narration and by the
// diagnostics that used to print raw integers.
const char *prov_phase_to_str(uint8_t phase);
const char *config_phase_to_str(uint8_t phase);

// BTHome button event 0x01: a single press. The base only needs this one (the press that releases a gate).
inline constexpr uint8_t BUTTON_EVENT_PRESS = 0x01;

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

class ShellyBluBtHomeDevice : public ShellyBluDevice,
                              public ShellyBluTaskHost,
                              public DeviceSettingsSession,
                              public ProvisioningHost,
                              public Component {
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

  // The provisioning phases live with the task (shelly_blu_provisioning_task.h); the models name them here.
  using ProvPhase = shelly_blu_bridge::ProvPhase;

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

  ShellyBluBtHomeDevice() : runner_(*this) {}

  // --- ShellyBluTaskHost ---
  ShellyBluLink &link() override;
  void task_set_timeout(const char *name, uint32_t ms, std::function<void()> &&fn) override {
    this->set_timeout(name, ms, std::move(fn));
  }
  void task_cancel_timeout(const char *name) override { this->cancel_timeout(name); }
  void task_defer(std::function<void()> &&fn) override { this->defer(std::move(fn)); }
  bool task_active(const ShellyBluTask *task) const override { return this->runner_.active() == task; }

  void setup()       override;
  void loop()        override {}
  // Prints where this device's key and bond PIN come from, so a pairing problem can be told apart from a
  // lost key at the first look at the log. Never prints a key or a PIN.
  void dump_config() override;

  // Passive during normal operation; active only while provisioning or configuring.
  // While waiting for the physical press between bond and passkey write, stay passive —
  // otherwise the bridge reconnects on the very next advertisement and the gate below
  // never has a chance to hold.
  // How long a config request waits for its press (or, on a model that needs none, for the device to show up).
  uint32_t config_press_timeout_ms_() const {
    return profile().press_gate_blocks_connect ? CONFIG_PRESS_TIMEOUT_MS : CONFIG_PRESS_TIMEOUT_SOFT_GATE_MS;
  }
  bool needs_connection()  const override {
    if (prov_task_.waiting_for_press()) return false;
    // Parked before the bond until the device shows a sign of life (see ProvisioningGate).
    if (prov_task_.waiting_for_gate()) return false;
    // A config request waits for its press (see ProvisioningProfile::press_gate_blocks_connect).
    if (waiting_for_button_press_ && profile().press_gate_blocks_connect) return false;
    // Outside pairing mode the device accepts the connection and drops it again within
    // ~100 ms (status 19), so connecting before the flag shows up only burns the bond.
    if (prov_task_.waiting_for_pairing_mode()) return false;
    // Hold off the key read until the device has had time to reboot and generate it.
    if (prov_task_.key_read_held_back())
      return false;
    return prov_task_.active() || config_phase_ != ButtonConfigPhase::NONE;
  }
  bool needs_rpc_channel() const override { return false; }
  // Phase 1 needs encryption (MITM bond). Phases 2-3 don't (we already authenticated via passkey write).
  // Config phases (multiclick): Per Shelly API docs, multiclick config may require "Write bonded".
  // IMPORTANT: We return false here to let the BUTTON initiate encryption instead of ESP32.
  // Why: When ESP32 calls ble_gap_security_initiate(), we get rc=2 (already in progress) race condition.
  //      Button automatically initiates encryption when it detects a bonded MAC address.
  //      By waiting passively, Event 27 arrives and encryption succeeds.
  bool needs_encryption() const override {
    if (prov_task_.waiting_for_gate()) return false;
    // Multiclick config & Device info read: Let button initiate encryption (passive mode)
    // This avoids rc=2 race condition and allows encryption to complete naturally
    // We wait 1-2s in on_connected() to let button start encryption, then check status
    if (config_phase_ == ButtonConfigPhase::MULTICLICK) return false;
    // device_info uses PASSIVE encryption (device initiates it, we just wait + verify in
    // device_info_wait). Active ble_gap_security_initiate races (rc=2) and times out on
    // Shelly BLU. require_encryption_for_device_info_() still gates the read.
    if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) return false;

    return prov_task_.phase() == ProvPhase::BOND;
  }

  bool is_bonding() const override { return prov_task_.phase() == ProvPhase::BOND; }

  void on_bthome_data(const BtHomeData &data)  override;
  void on_unencrypted_frame(const BtHomeData &data) override;
  void on_shelly_adv_flags(uint16_t flags)      override;
  void on_connected()                           override;
  void on_disconnected()                        override;
  void on_connect_failed()                      override;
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
  // The name the generated code uses (common.configure_device), the same on every model.
  void set_ble_pairing_passkey(uint32_t p) { this->set_ble_passkey(p); }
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

  // --- Bindkey ---
  // Writes the key this device is decoded with (from flash or the YAML) to the log, in full. No
  // connection to the device is made, so it works for every model that has a key.
  void log_encryption_key();

  // --- Beacon Mode Configuration ---
  // Enable/disable beacon mode (required for locate/find function).
  // Triggers BLE connection to write the config. User must press button to confirm.
  void set_beacon_enabled(bool enabled);
  bool get_beacon_enabled() const { return beacon_task_.enabled(); }
  void set_beacon_switch_entity(switch_::Switch *s) { beacon_task_.set_entity(s); }

  // --- Locate/Find Button ---
  // Trigger locate: button will beep + LED blink for ~30 seconds.
  // Connects immediately (no button press required).
  // PREREQUISITE: Beacon Mode must be enabled first!
  void trigger_locate();

  // --- Device Info Read ---
  // Read firmware version + JWT + config states from device.
  // Connects immediately (no button press required).
  // Virtual: the fixed handles this reads are the Button1 layout. A model whose GATT table differs (the
  // Wall Switch 4) replaces it with a session that reads by UUID.
  virtual void trigger_device_info_read();
  // False on a model whose JWT, key and bootloader MAC are not where the Button1 has them (RC Button 4).
  virtual bool device_info_reads_identity_() const { return true; }
  void set_firmware_version_sensor(text_sensor::TextSensor *s) { ensure_device_info_().set_firmware_sensor(s); }
  void set_model_number_sensor(text_sensor::TextSensor *s) { ensure_device_info_().set_model_sensor(s); }
  void set_bootloader_mac_sensor(text_sensor::TextSensor *s) { ensure_device_info_().set_bootloader_mac_sensor(s); }
  void set_max_clicks_sensor(text_sensor::TextSensor *s) { ensure_device_info_().set_max_clicks_sensor(s); }
  void set_status_sensor(text_sensor::TextSensor *s) { ensure_device_info_().set_status_sensor(s); }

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
  // Mirrors the provisioning/config flow so it can be followed in Home Assistant instead
  // of in the log. Distinct from status_sensor_, which carries the device's own BLE status
  // byte and is only written at the end of a device-info read.
  void set_provisioning_status_sensor(text_sensor::TextSensor *s) { prov_status_sensor_ = s; }
  void set_bthome_sample_sensor(text_sensor::TextSensor *s) { sample_read_task_.set_sensor(s); }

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

  // Characteristic UUIDs in NimBLE little-endian byte order (public for callback access)
  // Passkey:        0ffb7104-860c-49ae-8989-1f946d5f6c03
  // Encryption Key: eb0fb41b-af4b-4724-a6f9-974f55aba81a
  // Multiclick:     35c8a5e2-1cac-4b03-8386-eb6846a1776e
  // Buzzer Enable:  dd78bf35-7680-484e-ad86-1bc1e7738e14
  // Beacon Mode:    cb9e957e-952d-4761-a7e1-4416494a5bfa
  // Locate Trigger: 5b026510-4088-c297-46d8-be6c736a087b
  // Device Time:    d56a3410-115e-41d1-945b-3a7f189966a1
  // Firmware Ver:   00002a26-0000-1000-8000-00805f9b34fb (Standard BLE Device Info Service)
  // (moved to namespace level with the provisioning task; the references keep the old spelling working)
  static constexpr const uint8_t (&UUID_PASSKEY_LE)[16] = shelly_blu_bridge::UUID_PASSKEY_LE;
  static constexpr const uint8_t (&UUID_ENC_KEY_LE)[16] = shelly_blu_bridge::UUID_ENC_KEY_LE;
  // Beacon Mode:    cb9e957e-952d-4761-a7e1-4416494a5bfa
  // Locate Trigger: 5b026510-4088-c297-46d8-be6c736a087b
  // Device Time:    d56a3410-115e-41d1-945b-3a7f189966a1
  static constexpr const uint8_t (&UUID_DEVICE_TIME_LE)[16] = shelly_blu_bridge::UUID_DEVICE_TIME_LE;

  // Factory Reset:  b0a7e40f-2b87-49db-801c-eb3686a24bdb
  // BTHome Sample:  d52246df-98ac-4d21-be1b-70d5f66a5ddb

 protected:
  // Writes the key to flash, in loop(). Safe from any thread.
  void save_key_to_flash_();

  // Locate, factory reset and BTHome sample run as tasks (shelly_blu_basic_tasks.h). config_phase_ still
  // carries their old phase while they run, so the checks that look at it keep working until every
  // flow has moved.
  bool start_task_(ShellyBluTask *task, ButtonConfigPhase phase);
  // Created on first use (a sensor, the read button, a request); see ensure_device_info_().
  DeviceInfoTask &ensure_device_info_();
  DeviceInfoTask *device_info_task_{nullptr};
  FactoryResetTask factory_reset_task_;
  LocateTask locate_task_;
  SwitchSettingTask beacon_task_{"beacon", UUID_BEACON_MODE_LE, false};
  SampleReadTask sample_read_task_;
  DeviceSettingsTask device_settings_task_{*this};

  // The persistent state (NVS, one record per device). The base owns the record and the remembered passkey;
  // a model with more to remember fills and applies its part through the two hooks.
  // From loop() only: ESPHome's list of pending preference writes has no lock. Everything a BLE callback can reach
  // goes through request_state_cache_save_().
  void save_state_cache_();
  void request_state_cache_save_() {
    this->defer([this]() { this->save_state_cache_(); });
  }
  void load_state_cache_();
  virtual void fill_state_cache_(ButtonStateCache &cache) const {}
  virtual void apply_state_cache_(const ButtonStateCache &cache) {}
  // Pushes what was restored to the entities.
  virtual void publish_cached_settings_() {}
  // Called after every connect with no task running (the Button1 reads the firmware version here).
  virtual void on_idle_connected_();
  // The part of a BTHome frame the base does not handle itself: button events, dedupe, callbacks.
  virtual void on_bthome_events_(const BtHomeData &data) {}

  float   battery_        = NAN;
  uint32_t mic_failure_count_ = 0;  // frames that failed verification; the models with a counter sensor keep their own
  bool unencrypted_warned_ = false;

  // --- Encryption ---
  bool    has_encryption_key_ = false;
  bool    key_from_flash_     = false;  // loaded from NVS or read during pairing, as opposed to the YAML
  uint8_t encryption_key_[16] = {};

  // --- Provisioning ---
  // The provisioning run: phase, gates, timers (shelly_blu_provisioning_task.h).
  ProvisioningTask    prov_task_{*this, *this};
  uint32_t            passkey_     = 123456;
  uint32_t            ble_passkey_ = 0;
  bool                ble_passkey_pinned_ = false;
  // Restored from flash in load_state_cache_(); 0 means "never provisioned by us".
  uint32_t            remembered_passkey_ = 0;
  // --- Narration state ---
  // The pending user action, repeated by the reminder interval until it arrives.
  const char *        pending_action_short_   = nullptr;
  uint32_t            pending_action_until_ms_ = 0;
  uint8_t             pending_action_step_    = 0;
  ESPPreferenceObject pref_;
  ESPPreferenceObject state_pref_;

  // --- Configuration ---
  ButtonConfigPhase   config_phase_     = ButtonConfigPhase::NONE;
  bool                waiting_for_button_press_ = false;  // Waiting for physical button press to trigger config
  uint8_t             config_connect_failures_ = 0;      // connect attempts of the running config task that timed out
  
  sensor::Sensor *battery_sensor_ = nullptr;
  text_sensor::TextSensor *prov_status_sensor_ = nullptr;    // Provisioning/config flow


  // Lazy: most devices never define the trigger, and this costs 4 bytes instead of 12
  // while nothing is registered.
  LazyCallbackManager<void(bool)> pairing_finished_cb_;

 protected:
  ShellyBluTaskRunner runner_;
  // ShellyBluTaskHost: ending a task also clears the phase the task ran under.
  void task_done(ShellyBluTask *task, bool ok) override;
  void task_finish(ShellyBluTask *task, const char *result) override;
  void task_fail(ShellyBluTask *task, const char *reason, const char *hint) override;
  void task_settings_changed() override;
  void task_device_reset() override;
  // DeviceSettingsSession: hand the task's connect and disconnect to the model's hooks.
  void settings_connected() override { on_device_settings_connected_(); }
  void settings_ended(bool connected) override { on_device_settings_ended_(connected); }
  bool task_requires_encryption() const override { return require_encryption_for_device_info_(); }
  // True on the models that log and dispatch every button event themselves (one line per button), so the
  // base does not log the same event a second time.
  virtual bool dispatches_per_button_events_() const { return false; }
  // The model's provisioning differences (see ProvisioningProfile). The default is the plain run.
  bool require_encryption_for_device_info_() const { return profile().info_requires_encryption; }
  bool passkey_write_without_response_() const { return profile().passkey_write_without_response; }
  bool prov_requires_button_press_() const { return profile().requires_button_press; }
  bool read_key_kick_connect_() const { return profile().kick_read_key_connect; }
  bool prov_requires_pairing_mode_() const { return profile().requires_pairing_mode; }
  bool supports_encrypted_bthome_() const { return profile().supports_encrypted_bthome; }
  bool is_waiting_for_prov_press_() const { return prov_task_.waiting_for_press(); }
  bool prov_gate_active_() const { return prov_task_.gate_active(); }
  // The press a config request waited for has arrived (or the device showed it is awake): connect.
  void release_config_gate_();
  // A frame that did not verify (stale key) still shows the device is awake: opens a hard press gate. Models that
  // handle `mic_failed` themselves call this too, or a config request would wait for a press it cannot read.
  void release_gate_on_unreadable_frame_();
  // The model-specific wording of the very first step. Returns the headline shown in the
  // banner (e.g. "HOLD THE BUTTON ON THE DEVICE NOW") plus up to two explanatory lines.
  // Models override this instead of the whole start_provisioning().
  virtual void announce_provisioning_instructions_();
  // The short version of that instruction for abort hints (a full sentence with a static lifetime, the hint is queued by pointer). Default: the button family
  // holds the button. Models override it together with announce_provisioning_instructions_().
  virtual const char *pairing_mode_hint_() const { return "hold its button until pairing mode starts, then try again"; }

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
  // The same frame as a banner, for a flow that needs nothing from the user (time sync, locate, ...): no
  // countdown, no reminder. It says what the bridge is about to do, because connecting can take seconds.
  void announce_notice_(const char *headline, const char *line1, const char *line2);
  void announce_action_(const char *headline, const char *short_headline, const char *line1,
                        const char *line2, uint32_t timeout_ms, uint8_t step);
  // Called by the reminder interval and when the action arrives.
  void action_done_(const char *what);
  void cancel_action_reminder_();
  void arm_action_reminder_();

  // Terminal paths. Each cancels every timer, clears every waiting flag, resets the phase
  // and emits exactly one verdict, so "did it stop?" is never a guess.
  void abort_provisioning_(const char *reason, const char *hint) { prov_task_.abort(reason, hint); }
  void finish_provisioning_() { prov_task_.finish(); }
  // For a model that wrote another passkey than the configured one: the device expects `passkey` from now on.
  void finish_provisioning_(uint32_t passkey) { prov_task_.finish(passkey); }
  // Announces the confirming press AND arms the timeout. Buzzer and beacon used to
  // announce one without ever arming the other, so ignoring the prompt hung the component
  // in a "busy" state that nothing ever cleared.
  void request_config_press_(const char *what_for);
  bool wait_for_device_to_connect_(const char *what_for);
  void fail_config_connect_();
  void arm_config_session_watchdog_();
  void abort_config_(const char *reason, const char *hint);
  void finish_config_(const char *result);
  void publish_prov_status_(const char *status);

  // The deferred-announcement queue. Every record holds only static string literals plus
  // small integers, so moving a message to the main loop costs no allocation; anything
  // variable (the key, the attempt count) is read from members when the line is printed.
  // A ring rather than a single slot because a step and its banner are queued back to
  // back and would otherwise overwrite each other before the loop runs.
  enum class AnnounceKind : uint8_t { STEP, BANNER, NOTICE, REMINDER, ABORT, CONFIG_ABORT, DONE, DONE_NO_KEY, CONFIG_DONE, HINT };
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
  std::string log_label_() const;
  ProvPhase get_prov_phase_() const { return prov_task_.phase(); }
  ButtonConfigPhase get_config_phase_() const { return config_phase_; }
  // A model starts its settings session with this (then asks for the press with request_config_press_).
  void begin_device_settings_() { start_task_(&device_settings_task_, ButtonConfigPhase::DEVICE_SETTINGS); }
  // DEVICE_SETTINGS hooks. on_connected: the link is up and encrypted (if the model asks for it);
  // a model that starts such a session must override it, do the work and disconnect when done.
  // ended: called once per session, on the disconnect that closes it (connected=true) or when the
  // press wait times out without any connection (connected=false); the place to roll back
  // optimistic entity state.
  virtual void on_device_settings_connected_() {}
  virtual void on_device_settings_ended_(bool connected) {}
  void set_prov_phase_(ProvPhase p) { prov_task_.set_phase(p); }
  uint32_t get_passkey_() const { return passkey_; }
  uint32_t get_ble_passkey_override_() const {
    return (ble_passkey_pinned_ && ble_passkey_ != 0) ? ble_passkey_ : 0;
  }
  uint32_t get_remembered_passkey_() const { return remembered_passkey_; }
  void remember_passkey_(uint32_t passkey);
  // For a model that replaces start_provisioning(): sets the end of the whole-run window that the banners
  // count down to. Without it the reminder interval sees 0 s left and stops at once.
  void arm_prov_deadline_() { prov_task_.arm_deadline(); }
  bool is_waiting_for_button_press_() const { return waiting_for_button_press_; }

  // --- ProvisioningHost (what the provisioning task asks of this device) ---
 public:
  // The model's provisioning differences (see ProvisioningProfile). The default is the plain run.
  const ProvisioningProfile &profile() const override {
    static const ProvisioningProfile plain{};
    return plain;
  }
  ShellyBluDevice *device() override { return this; }
  const uint8_t *mac() const override { return peer_addr_; }
  uint32_t last_adv_seen_ms() const override { return last_adv_seen_ms_; }
  uint8_t addr_type() const override { return peer_addr_type_; }
  uint32_t passkey() const override { return passkey_; }
  uint32_t ble_passkey() const override { return ble_passkey_; }
  void store_key(const uint8_t *key16) override;
  void remember_passkey(uint32_t passkey) override { remember_passkey_(passkey); }
  void announce_step(uint8_t step, const char *detail) override { announce_prov_step_(step, detail); }
  void announce_action(const char *headline, const char *short_headline, const char *line1, const char *line2,
                       uint32_t timeout_ms, uint8_t step) override {
    announce_action_(headline, short_headline, line1, line2, timeout_ms, step);
  }
  void announce_instructions() override { announce_provisioning_instructions_(); }
  void action_done(const char *what) override { action_done_(what); }
  void cancel_action_reminder() override { cancel_action_reminder_(); }
  uint8_t pending_action_step() const override { return pending_action_step_; }
  void announce_abort(const char *phase, uint8_t step, const char *reason, const char *hint) override;
  void announce_done() override;
  void announce_done_without_key() override;
  void publish_status(const char *status) override { publish_prov_status_(status); }
  const char *pairing_mode_hint() const override { return pairing_mode_hint_(); }
  void clear_config_press_wait() override { waiting_for_button_press_ = false; }
  void notify_pairing_finished(bool success) override;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
