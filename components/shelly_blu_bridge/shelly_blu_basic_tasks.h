#pragma once

// The small tasks every model can run: they open a connection, do one GATT operation and let go.
// Nothing here knows ShellyBluButton; a task gets its device only as a ShellyBluTaskHost.
//
// The device decides whether a task may start (it refuses while another job runs) and does the
// model-specific part of starting it (log line, forgetting a remembered passkey, asking the bridge for
// the connection). The task owns what happens once the link is up and when it goes down.

#include "shelly_blu_task.h"
#include "shelly_blu_uuids.h"

namespace esphome {
namespace text_sensor {
class TextSensor;
}  // namespace text_sensor

namespace shelly_blu_bridge {

// The model-specific settings session of the H&T (offsets) and the WS4 (device info): the device runs it
// on an encrypted link behind the usual press gate and implements the two hooks. The task only carries
// the connect and the disconnect over to them.
class DeviceSettingsSession {
 public:
  virtual ~DeviceSettingsSession() = default;
  // The link is up (and encrypted when the model asks for it): start the session.
  virtual void settings_connected() = 0;
  // Called once per session: on the disconnect that closes it (connected = true), or when the press wait
  // timed out without any connection (connected = false).
  virtual void settings_ended(bool connected) = 0;
};

class DeviceSettingsTask : public ShellyBluTask {
 public:
  explicit DeviceSettingsTask(DeviceSettingsSession &session) : session_(session) {}
  const char *name() const override { return "device_settings"; }
  bool needs_press_gate() const override { return true; }
  void on_start(ShellyBluTaskHost &host) override { this->connected_ = false; }
  void on_connected(ShellyBluTaskHost &host) override {
    this->connected_ = true;
    this->session_.settings_connected();
  }
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override {
    if (!this->connected_) {
      // The link never came up (no bond, the device refused the encrypted connection): nothing was written, so
      // this must not end as "done". task_fail also rolls the session's optimistic state back.
      host.task_fail(this, "the device refused the (encrypted) connection",
                     "if the bond is gone, pair the device again with its provisioning button, then repeat the change");
      return;
    }
    this->session_.settings_ended(true);
    host.task_finish(this, "done");
  }

 protected:
  DeviceSettingsSession &session_;
  bool connected_{false};
};

// Writes the factory-reset characteristic. The device resets and drops the link with an expected status
// 19, which completes the task. DESTRUCTIVE.
class FactoryResetTask : public ShellyBluTask {
 public:
  const char *name() const override { return "factory_reset"; }
  void on_start(ShellyBluTaskHost &host) override { this->written_ = false; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;
  bool on_status_19(ShellyBluTaskHost &host) override;

 protected:
  bool written_{false};  // the device acknowledged the reset command
};

// Reads the latest raw BTHome advertisement payload from the device and publishes it as hex.
class SampleReadTask : public ShellyBluTask {
 public:
  void set_sensor(text_sensor::TextSensor *sensor) { this->sensor_ = sensor; }
  const char *name() const override { return "bthome_sample"; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;

 protected:
  text_sensor::TextSensor *sensor_{nullptr};
};

// Writes the locate trigger: the device beeps and blinks for about 30 seconds. The caller has checked
// that the beacon mode is on.
class LocateTask : public ShellyBluTask {
 public:
  const char *name() const override { return "locate"; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
