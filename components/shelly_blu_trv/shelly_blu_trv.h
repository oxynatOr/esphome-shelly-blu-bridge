#pragma once

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/components/number/number.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/select/select.h"
#include "esphome/components/text/text.h"
#include "../shelly_blu_bridge/shelly_blu_bridge.h"
#include "trv_queue.h"
#include "trv_settings.h"
#include "trv_status.h"

namespace esphome {
namespace shelly_blu_trv {

// One step of the queue the TRV works through once it is connected: an RPC call, or (run set) something else that
// needs the connection; that one has to end by calling process_queue_() or disconnect_if_idle_().
struct QueuedCommand {
  std::string method;
  std::string params;
  std::function<std::string()> make_params;  // if set, builds the params when the command is sent
  shelly_blu_bridge::RpcCallback callback;
  std::function<void()> run;
};

// ==================== ShellyBluTrv ====================

class ShellyBluTrv : public shelly_blu_bridge::ShellyBluDevice, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override {}

  // --- ShellyBluDevice interface ---
  void on_bthome_data(const shelly_blu_bridge::BtHomeData &data) override;
  void on_connected() override;
  void on_disconnected() override;
  bool needs_connection() const override {
    return pairing_requested_ || (is_paired_ && !command_queue_.empty());
  }
  // It advertises every 8 to 9 s. Not while pairing: that keeps the long connection attempt.
  bool connects_when_heard() const override { return !pairing_requested_; }
  uint32_t connect_retry_ms() const override { return connect_retry_ms_; }
  // The pairing run creates the bond: "no bond yet" on its connect is expected, not a failure to announce.
  bool is_bonding() const override { return pairing_requested_; }

  // The PIN the TRV asks for once a passkey is set on it (0 = none: Just Works).
  void set_passkey(uint32_t passkey) { passkey_ = passkey; }
  uint32_t get_ble_passkey() const override { return passkey_; }
  const char *ble_passkey_source() const override { return "yaml"; }

  // --- GATT handle config (from YAML, applied to bridge when connecting) ---
  void set_handle_data(uint16_t h) { handle_data_ = h; }
  void set_handle_rx(uint16_t h)   { handle_rx_   = h; }
  void set_handle_cccd(uint16_t h) { handle_cccd_ = h; }
  void set_handle_tx(uint16_t h)   { handle_tx_   = h; }
  void set_bthome_force_update(uint16_t count)  { bthome_fore_update_count   = count; }
  void set_status_interval(uint32_t ms)         { status_interval_ms_ = ms; }
  void set_problem_status_interval(uint32_t ms) { problem_status_interval_ms_ = ms; }
  void set_connect_retry_time(uint32_t ms)      { connect_retry_ms_ = ms; }

  uint16_t get_handle_data() const override { return handle_data_; }
  uint16_t get_handle_rx()   const override { return handle_rx_;   }
  uint16_t get_handle_cccd() const override { return handle_cccd_; }
  uint16_t get_handle_tx()   const override { return handle_tx_;   }
  uint16_t get_bthome_force_update() const { return bthome_fore_update_count; }

  

  // --- Actions (called by Climate / Button entities) ---
  void set_target_temperature(float temp_c);
  void set_boost(uint16_t duration_s = 0);
  void clear_boost();
  void set_override(float temp_c, uint16_t duration_s);
  void clear_override();
  void set_enable(bool enable);
  void set_external_temperature(float temp_c);
  void set_valve_position(uint8_t percent);
  void set_min_valve_position(uint8_t percent);
  void calibrate();
  void request_status_update();
  void start_pairing();
  // The global pair button talks to ShellyBluDevice, which calls this; the TRV's verb is
  // start_pairing(). Note its advertisement has never been checked for the pairing-mode
  // flag, so in practice the global button will not reach it yet.
  void start_provisioning() override { this->start_pairing(); }
  void reboot();
  void factory_reset();
  void show_message(const std::string &msg);  // up to 4 characters fit the display

  // Sets the TRV's clock (Sys.SetTime): it starts at 00:00 after every restart, and its schedules need the time.
  // Needs time_id in the YAML. Done by itself after a restart of the bridge and then once a day.
  void sync_time();

  // Diagnostic: asks whether the TRV has the encryption key characteristic of the other BLU devices (the one that
  // holds the key for encrypted BTHome advertisements) and logs the answer. The key itself is never logged.
  void probe_encryption();

  // Writes the passkey of the YAML to the TRV as its PIN; only a factory reset of the TRV removes it. Does nothing
  // when the TRV already has an encryption key. 10 s later the key and the stored passkey are checked and logged.
  // Firmware v1.5.2 keeps the passkey but makes no key: its advertisements stay unencrypted.
  void write_passkey();

  // --- Flag control (floor_heating, accel, auto_calibrate, anticlog, silent_mode) ---
  void set_flag(const std::string &flag);
  void clear_flag(const std::string &flag);

  // --- Convenience flag wrappers ---
  void set_silent_mode(bool enable)    { enable ? set_flag("silent_mode")    : clear_flag("silent_mode"); }
  void set_anticlog(bool enable)       { enable ? set_flag("anticlog")       : clear_flag("anticlog"); }
  void set_auto_calibrate(bool enable) { enable ? set_flag("auto_calibrate") : clear_flag("auto_calibrate"); }
  void set_floor_heating(bool enable)  { enable ? set_flag("floor_heating")  : clear_flag("floor_heating"); }
  void set_accel(bool enable)          { enable ? set_flag("accel")          : clear_flag("accel"); }

  // --- State getters ---
  float get_current_temperature() const { return current_temp_; }
  float get_target_temperature()  const { return target_temp_;  }
  bool  is_enabled()              const { return enabled_;       }
  bool  is_boost_active()         const { return boost_active_;  }

  // --- Entity registration ---
  void set_climate(climate::Climate *c) { climate_ = c; }
  void set_battery_sensor(sensor::Sensor *s)     { battery_sensor_     = s; }
  void set_valve_sensor(sensor::Sensor *s)       { valve_sensor_       = s; }
  void set_temperature_sensor(sensor::Sensor *s) { temperature_sensor_ = s; }
  void set_errors_sensor(text_sensor::TextSensor *s) { errors_sensor_ = s; }
  void set_problem_sensor(binary_sensor::BinarySensor *s) { problem_sensor_ = s; }
  void set_time_component(time::RealTimeClock *t) { time_ = t; }

  // --- Settings entities (number, switch, select, text; see trv_settings.h). They register themselves by index. ---
  void attach_setting(uint8_t idx, number::Number *e)  { this->settings_[idx].num = e; }
  void attach_setting(uint8_t idx, switch_::Switch *e) { this->settings_[idx].sw = e; }
  void attach_setting(uint8_t idx, select::Select *e)  { this->settings_[idx].sel = e; }
  void attach_setting(uint8_t idx, text::Text *e)      { this->settings_[idx].txt = e; }
  // Writes one setting (a number as Home Assistant shows it, a switch 1/0, a select or text as `text`) and reads the
  // settings back afterwards: the entity shows what the TRV reports, so a refused write leaves the old value.
  void write_setting(uint8_t idx, double value, const std::string &text = "");

  void add_on_state_callback(std::function<void()> &&cb) { state_callbacks_.add(std::move(cb)); }

 protected:
  // --- Command queue ---
  void queue_command_(const std::string &method, const std::string &params = "",
                      shelly_blu_bridge::RpcCallback callback = nullptr);
  void queue_action_(std::function<void()> run);
  void maybe_sync_time_();
  void write_passkey_(bool verify_only);
  void check_passkey_stored_();
  void push_command_(QueuedCommand &&cmd);
  void process_queue_();
  void go_on_();
  // on_connected() / on_disconnected() come from the NimBLE task; these do the work, in loop(). The command queue and
  // the state are only touched there.
  void handle_connected_();
  void handle_disconnected_();
  void on_pairing_window_over_();
  // The framed request to press the button, with the time left. Repeats itself until the pairing run ends.
  void announce_pairing_(bool first);
  // The bridge serves several devices: its current link may belong to another one.
  bool link_is_ours_() const;
  void disconnect_own_link_();
  void read_settings_step_(uint8_t step);
  bool settings_step_used_(uint8_t step) const;
  void apply_settings_(const std::string &json);
  void refresh_remote_state_();
  void finish_refresh_();

  // --- RPC response handlers ---
  void on_get_status_(bool success, const std::string &json);
  void on_get_config_(bool success, const std::string &json);
  void on_get_device_info_(bool success, const std::string &json);
  void on_pairing_complete_(bool success, const std::string &json);

  // --- JSON helpers ---
  float       json_extract_float_(const std::string &json, const std::string &key);
  int         json_extract_int_(const std::string &json, const std::string &key);
  std::string json_extract_string_(const std::string &json, const std::string &key);
  bool        json_contains_(const std::string &json, const std::string &key);

  // --- Entity update ---
  void update_entities_();
  void save_paired_();

  // --- GATT handles (TRV-specific, default = Shelly BLU TRV firmware) ---
  uint16_t handle_data_ = 38;
  uint16_t handle_rx_   = 40;
  uint16_t handle_cccd_ = 41;
  uint16_t handle_tx_   = 43;

  uint16_t bthome_fore_update_count = 0;
  uint32_t status_interval_ms_         = 300000;  // how often the status is read
  uint32_t problem_status_interval_ms_ = 60000;   // ... while the TRV reports an error
  uint32_t connect_retry_ms_           = 8000;    // second connection attempt after a missed one (0 = none)

  // --- Cached TRV state ---
  float current_temp_ = NAN;
  float target_temp_  = NAN;
  float battery_      = NAN;
  int   valve_pos_    = -1;  // -1 = not read yet (the status carries it)
  bool  enabled_      = true;
  bool  calibrated_   = false;
  bool  boost_active_ = false;
  bool  refreshing_   = false;  // a refresh chain is running: no disconnect in between
  std::string firmware_version_;
  std::string device_id_;

  // --- Pairing / connection state ---
  bool     is_paired_         = false;
  bool     pairing_requested_ = false;
  uint32_t pairing_started_at_ = 0;
  uint32_t last_status_poll_  = 0;
  bool     initial_status_done_ = false;
  bool     status_failed_       = false;  // the last status poll failed, at status_failed_at_
  uint32_t status_failed_at_    = 0;

  // --- Command queue ---
  std::deque<QueuedCommand> command_queue_;
  // No further command on this connection: one failed, or the TRV is busy or restarts. The rest gets a fresh one.
  bool link_done_{false};
  // A command changed something, but the read-back was put off because more commands were waiting.
  bool refresh_due_{false};
  // Since when commands wait for the TRV to be heard, and whether the log says so already.
  uint32_t waiting_since_ms_{0};
  bool waiting_reported_{false};

  uint32_t passkey_ = 0;

  // --- Preferences ---
  ESPPreferenceObject pref_;

  // --- Entities ---
  climate::Climate *climate_            = nullptr;
  sensor::Sensor   *battery_sensor_     = nullptr;
  sensor::Sensor   *valve_sensor_       = nullptr;
  sensor::Sensor   *temperature_sensor_ = nullptr;
  text_sensor::TextSensor *errors_sensor_ = nullptr;
  binary_sensor::BinarySensor *problem_sensor_ = nullptr;
  time::RealTimeClock *time_ = nullptr;
  TrvErrors errors_;
  bool     time_synced_ = false;      // the clock was set since the bridge started
  uint32_t last_time_sync_ms_ = 0;

  struct SettingSlot {
    number::Number *num{nullptr};
    switch_::Switch *sw{nullptr};
    select::Select *sel{nullptr};
    text::Text *txt{nullptr};
  };
  SettingSlot settings_[SETTING_COUNT];
  bool     settings_try_made_ = false;  // a read of the settings was queued (retried every 5 min if it failed)
  bool     settings_read_ = false;
  uint32_t last_settings_try_ms_ = 0;
  bool has_settings_() const;

  CallbackManager<void()> state_callbacks_;

  bool connection_active_ = false;  // the open connection is the one to this TRV
  uint8_t bthome_skip_counter_ = 0;
  

 private:
  void disconnect_if_idle_();  

};

// ==================== ShellyBluTrvClimate ====================

class ShellyBluTrvClimate : public climate::Climate, public Component {
 public:
  void setup() override {}
  void dump_config() override {}

  void set_trv_device(ShellyBluTrv *device) {
    this->device_ = device;
    device->add_on_state_callback([this]() { this->update_state_(); });
    device->set_climate(this);
  }

  climate::ClimateTraits traits() override {
    auto traits = climate::ClimateTraits();
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
    traits.set_visual_min_temperature(4.0f);
    traits.set_visual_max_temperature(31.0f);
    traits.set_visual_temperature_step(0.5f);
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT});
    traits.set_supported_presets({climate::CLIMATE_PRESET_NONE, climate::CLIMATE_PRESET_BOOST});    
    return traits;
  }

  void control(const climate::ClimateCall &call) override {
    if (!this->device_) return;
    if (call.get_target_temperature().has_value())
      this->device_->set_target_temperature(*call.get_target_temperature());
    if (call.get_mode().has_value())
      this->device_->set_enable(*call.get_mode() != climate::CLIMATE_MODE_OFF);
    if (call.get_preset().has_value()) {
      if (*call.get_preset() == climate::CLIMATE_PRESET_BOOST) {
        this->device_->set_boost();
      } else if (*call.get_preset() == climate::CLIMATE_PRESET_NONE) {
        this->device_->clear_boost();
      }
    }
    this->publish_state();
  }

 protected:
  void update_state_() {
    if (!this->device_) return;
    float current = this->device_->get_current_temperature();
    float target  = this->device_->get_target_temperature();
    if (!std::isnan(current)) this->current_temperature = current;
    if (!std::isnan(target))  this->target_temperature  = target;
    this->preset = this->device_->is_boost_active() ? climate::CLIMATE_PRESET_BOOST : climate::CLIMATE_PRESET_NONE;
    this->mode = this->device_->is_enabled() ? climate::CLIMATE_MODE_HEAT : climate::CLIMATE_MODE_OFF;
    this->publish_state();
  }

  ShellyBluTrv *device_ = nullptr;
};

// ==================== Settings entities ====================
// None of them publishes in its control(): the state follows what the TRV reports after the write.

class ShellyBluTrvNumber : public number::Number {
 public:
  ShellyBluTrvNumber(ShellyBluTrv *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != 0xFF) parent->attach_setting(this->idx_, this);
  }

 protected:
  void control(float value) override { if (this->idx_ != 0xFF) this->parent_->write_setting(this->idx_, value); }
  ShellyBluTrv *parent_;
  uint8_t idx_;
};

class ShellyBluTrvSwitch : public switch_::Switch {
 public:
  ShellyBluTrvSwitch(ShellyBluTrv *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != 0xFF) parent->attach_setting(this->idx_, this);
  }

 protected:
  void write_state(bool state) override { if (this->idx_ != 0xFF) this->parent_->write_setting(this->idx_, state ? 1 : 0); }
  ShellyBluTrv *parent_;
  uint8_t idx_;
};

class ShellyBluTrvSelect : public select::Select {
 public:
  ShellyBluTrvSelect(ShellyBluTrv *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != 0xFF) parent->attach_setting(this->idx_, this);
  }

 protected:
  void control(const std::string &value) override { if (this->idx_ != 0xFF) this->parent_->write_setting(this->idx_, 0, value); }
  ShellyBluTrv *parent_;
  uint8_t idx_;
};

class ShellyBluTrvText : public text::Text {
 public:
  ShellyBluTrvText(ShellyBluTrv *parent, const char *conf) : parent_(parent), idx_(find_setting(conf)) {
    if (this->idx_ != 0xFF) parent->attach_setting(this->idx_, this);
  }

 protected:
  void control(const std::string &value) override { if (this->idx_ != 0xFF) this->parent_->write_setting(this->idx_, 0, value); }
  ShellyBluTrv *parent_;
  uint8_t idx_;
};

// ==================== ShellyBluTrvPairingButton ====================
// Generated via the shared generic macro; exposes set_button_device(ShellyBluTrv*).
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluTrvPairingButton, ShellyBluTrv, start_pairing)
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluTrvCalibrateButton, ShellyBluTrv, calibrate)
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluTrvTimeSyncButton, ShellyBluTrv, sync_time)
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluTrvProbeEncryptionButton, ShellyBluTrv, probe_encryption)
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluTrvSetPasskeyButton, ShellyBluTrv, write_passkey)

}  // namespace shelly_blu_trv
}  // namespace esphome
