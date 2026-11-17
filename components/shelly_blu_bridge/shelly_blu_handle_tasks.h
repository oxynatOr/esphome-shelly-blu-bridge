#pragma once

// Tasks that find their characteristic by handle range and write through the raw handle: the buzzer
// and beacon switches and the time sync of the Button1 family. Transitional, like shelly_blu_ble_utils.h:
// they move to UUID writes later (the discovery and the raw write then disappear from these classes).
//
// Connecting works in two steps for them: the first on_connected() exchanges the MTU, the second (the
// bridge calls it again when that is done) runs the discovery and the write.

#include "shelly_blu_ble_utils.h"
#include "shelly_blu_task.h"

// NimBLE types, declared at global scope like the NimBLE headers do.
struct ble_gatt_error;
struct ble_gatt_attr;

namespace esphome {
namespace switch_ {
class Switch;
}  // namespace switch_
namespace time {
class RealTimeClock;
}  // namespace time

namespace shelly_blu_bridge {

// One on/off setting of the device written to one characteristic (buzzer enable, beacon mode). The
// device keeps no copy of the value: it asks the task, restores it from flash through restore() and
// hears about a change through ShellyBluTaskHost::task_settings_changed().
class SwitchSettingTask : public ShellyBluTask {
 public:
  // what: "buzzer" or "beacon", used in the log lines. uuid: text form, as discovery compares it.
  SwitchSettingTask(const char *what, const char *uuid, uint16_t initial_handle, bool initial_enabled)
      : what_(what), uuid_(uuid), handle_(initial_handle), enabled_(initial_enabled), desired_(initial_enabled) {}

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
  static void discovery_trampoline_(void *user_data, bool found);
  static int write_cb_(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                       void *arg);
  void on_discovery_complete_(bool found);
  void write_();
  void on_write_complete_(bool success);

  const char *what_;
  const char *uuid_;
  uint16_t handle_;
  bool enabled_;
  bool desired_;
  bool pending_{false};
  bool discovery_started_{false};
  switch_::Switch *entity_{nullptr};
  ShellyBluTaskHost *host_{nullptr};
  BleCharDiscoveryJob job_{};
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
  static void discovery_trampoline_(void *user_data, bool found);
  static int write_cb_(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                       void *arg);
  void on_discovery_complete_(bool found);
  void write_();
  void on_write_complete_(bool success);

  time::RealTimeClock *time_{nullptr};
  uint16_t handle_{0};
  bool discovery_started_{false};
  ShellyBluTaskHost *host_{nullptr};
  BleCharDiscoveryJob job_{};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
