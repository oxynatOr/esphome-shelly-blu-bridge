#pragma once

// The buzzer and beacon switches and the time sync of the Button1 family: one write to one characteristic,
// found by its UUID (ShellyBluLink::gatt_write_char does the discovery itself, as the locate, factory reset
// and sample read do). The name of the file is from the time they wrote through handles they discovered.

#include "shelly_blu_task.h"

namespace esphome {
namespace switch_ {
class Switch;
}  // namespace switch_
namespace time {
class RealTimeClock;
}  // namespace time

namespace shelly_blu_bridge {

// Characteristic UUIDs, 128 bit in NimBLE byte order (the full reverse of the text form).
// Buzzer enable: dd78bf35-7680-484e-ad86-1bc1e7738e14, beacon mode: cb9e957e-952d-4761-a7e1-4416494a5bfa,
// device time: d56a3410-115e-41d1-945b-3a7f189966a1.
extern const uint8_t UUID_BUZZER_ENABLE_LE[16];
extern const uint8_t UUID_BEACON_MODE_LE[16];
extern const uint8_t UUID_DEVICE_TIME_LE[16];

// One on/off setting of the device written to one characteristic (buzzer enable, beacon mode). The
// device keeps no copy of the value: it asks the task, restores it from flash through restore() and
// hears about a change through ShellyBluTaskHost::task_settings_changed().
class SwitchSettingTask : public ShellyBluTask {
 public:
  // what: "buzzer" or "beacon", used in the log lines. uuid: the characteristic, NimBLE byte order.
  SwitchSettingTask(const char *what, const uint8_t *uuid_le, bool initial_enabled)
      : what_(what), uuid_(uuid_le), enabled_(initial_enabled), desired_(initial_enabled) {}

  void set_entity(switch_::Switch *entity) { this->entity_ = entity; }
  bool enabled() const { return this->enabled_; }
  // A value from the cache or read from the device: becomes the current and the desired one.
  void restore(bool enabled) {
    this->enabled_ = enabled;
    this->desired_ = enabled;
  }
  // The user asked for this value; it is written once the task runs.
  void request(bool desired) {
    this->desired_ = desired;
    this->pending_ = true;
  }
  void publish_state() const;

  const char *name() const override { return this->what_; }
  bool needs_press_gate() const override { return true; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;

 protected:
  void on_write_complete_(ShellyBluTaskHost &host, bool success);

  const char *what_;
  const uint8_t *uuid_;
  bool enabled_;
  bool desired_;
  bool pending_{false};
  switch_::Switch *entity_{nullptr};
};

// Writes the current time (Unix seconds, little endian) to the device-time characteristic.
class TimeSyncTask : public ShellyBluTask {
 public:
  void set_time_component(time::RealTimeClock *time) { this->time_ = time; }
  time::RealTimeClock *time_component() const { return this->time_; }

  const char *name() const override { return "time_sync"; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;

 protected:
  void on_write_complete_(ShellyBluTaskHost &host, bool success);

  time::RealTimeClock *time_{nullptr};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
