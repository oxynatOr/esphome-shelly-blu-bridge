#pragma once

// The Button1 features on top of ShellyBluBtHomeDevice: button events (press, double, triple, long, hold),
// multiclick speed, buzzer, beacon, locate, time sync and the device info read. The models that have some
// of these derive from it for now.

#include "esphome/components/button/button.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/time/real_time_clock.h"
#include "shelly_blu_bt_home_device.h"
#include "shelly_blu_device_info_tasks.h"
#include "shelly_blu_handle_tasks.h"

namespace esphome {
namespace shelly_blu_bridge {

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

  ShellyBluButton() { multiclick_task_.set_info_task(&device_info_task_); }

  // --- Multiclick Speed Configuration ---
  // Set multiclick speed (0-5): [800, 550, 300, 150, 90, 55] ms.
  // Triggers BLE connection to write the speed. User must press button to confirm.
  void set_multiclick_speed(uint8_t speed);
  // Cycle through speeds 0->1->2->3->4->5->0.
  void cycle_multiclick_speed();
  // Get current multiclick speed (0-5).
  uint8_t get_multiclick_speed() const { return multiclick_task_.speed(); }
  // Get multiclick delay in milliseconds for current speed.
  uint16_t get_multiclick_delay_ms() const;

  // --- Buzzer Configuration ---
  // Enable/disable button buzzer (beep on press).
  // Triggers BLE connection to write the config. User must press button to confirm.
  void set_buzzer_enabled(bool enabled);
  bool get_buzzer_enabled() const { return buzzer_task_.enabled(); }

  // --- Beacon Mode Configuration ---
  // Enable/disable beacon mode (required for locate/find function).
  // Triggers BLE connection to write the config. User must press button to confirm.
  void set_beacon_enabled(bool enabled);
  bool get_beacon_enabled() const { return beacon_task_.enabled(); }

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

  // --- Device Info Read ---
  // Read firmware version + JWT + config states from device.
  // Connects immediately (no button press required).
  // Virtual: the fixed handles this reads are the Button1 layout. A model whose GATT table differs (the
  // Wall Switch 4) replaces it with a session that reads by UUID.
  virtual void trigger_device_info_read();

  // --- Entity registration ---
  void set_firmware_version_sensor(text_sensor::TextSensor *s) { device_info_task_.set_firmware_sensor(s); }
  void set_model_number_sensor(text_sensor::TextSensor *s) { device_info_task_.set_model_sensor(s); }
  void set_bootloader_mac_sensor(text_sensor::TextSensor *s) { device_info_task_.set_bootloader_mac_sensor(s); }
  void set_multiclick_speed_sensor(text_sensor::TextSensor *s) { multiclick_task_.set_speed_sensor(s); }
  void set_multiclick_select_entity(select::Select *s) { multiclick_task_.set_select_entity(s); }
  void set_max_clicks_sensor(text_sensor::TextSensor *s) { device_info_task_.set_max_clicks_sensor(s); }
  void set_status_sensor(text_sensor::TextSensor *s) { device_info_task_.set_status_sensor(s); }
  void set_time_component(time::RealTimeClock *time_comp) { time_sync_task_.set_time_component(time_comp); }
  void set_buzzer_switch_entity(switch_::Switch *s) { buzzer_task_.set_entity(s); }
  void set_beacon_switch_entity(switch_::Switch *s) { beacon_task_.set_entity(s); }

  // --- Per-event callbacks (add multiple via YAML automations) ---
  void add_on_press_callback(std::function<void()> &&cb)         { press_cb_.add(std::move(cb)); }
  void add_on_double_press_callback(std::function<void()> &&cb)  { double_press_cb_.add(std::move(cb)); }
  void add_on_triple_press_callback(std::function<void()> &&cb)  { triple_press_cb_.add(std::move(cb)); }
  void add_on_long_press_callback(std::function<void()> &&cb)    { long_press_cb_.add(std::move(cb)); }
  void add_on_hold_callback(std::function<void()> &&cb)          { hold_cb_.add(std::move(cb)); }

  uint8_t get_last_event_raw() const { return last_event_; }
  static const char *event_to_str(uint8_t event);

  // Characteristic UUIDs in NimBLE little-endian byte order (public for callback access)
  // Multiclick:     35c8a5e2-1cac-4b03-8386-eb6846a1776e
  // Buzzer Enable:  dd78bf35-7680-484e-ad86-1bc1e7738e14
  // Beacon Mode:    cb9e957e-952d-4761-a7e1-4416494a5bfa
  // Locate Trigger: 5b026510-4088-c297-46d8-be6c736a087b
  // Device Time:    d56a3410-115e-41d1-945b-3a7f189966a1
  // Firmware Ver:   00002a26-0000-1000-8000-00805f9b34fb (Standard BLE Device Info Service)
  static const uint8_t UUID_BUZZER_ENABLE_LE[16];
  static const uint8_t UUID_BEACON_MODE_LE[16];
  static const uint8_t UUID_DEVICE_TIME_LE[16];

 protected:
  void fill_state_cache_(ButtonStateCache &cache) const override;
  void apply_state_cache_(const ButtonStateCache &cache) override;
  void publish_cached_settings_() override;
  void on_idle_connected_() override;
  void on_bthome_events_(const BtHomeData &data) override;

  // Locate runs as a task (shelly_blu_tasks.h); buzzer, beacon and time sync (shelly_blu_handle_tasks.h) keep
  // their own state; multiclick speed and the device info read are in shelly_blu_device_info_tasks.h.
  LocateTask locate_task_;
  SwitchSettingTask buzzer_task_{"buzzer", "dd78bf35-7680-484e-ad86-1bc1e7738e14", 0x002B, true};
  SwitchSettingTask beacon_task_{"beacon", "cb9e957e-952d-4761-a7e1-4416494a5bfa", 0x001F, false};
  TimeSyncTask time_sync_task_;
  MulticlickTask multiclick_task_;
  DeviceInfoTask device_info_task_{&multiclick_task_, &buzzer_task_, &beacon_task_};

  uint8_t last_packet_id_ = 0;
  bool    has_last_packet_id_ = false;  // a flag, not a sentinel: 0xFF is a valid packet id
  uint8_t last_event_     = 0x00;
  CallbackManager<void()> press_cb_;
  CallbackManager<void()> double_press_cb_;
  CallbackManager<void()> triple_press_cb_;
  CallbackManager<void()> long_press_cb_;
  CallbackManager<void()> hold_cb_;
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
