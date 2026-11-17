#pragma once

// The small tasks every model can run: they open a connection, do one GATT operation and let go.
// Nothing here knows ShellyBluButton; a task gets its device only as a ShellyBluTaskHost.
//
// The device decides whether a task may start (it refuses while another job runs) and does the
// model-specific part of starting it (log line, forgetting a remembered passkey, asking the bridge for
// the connection). The task owns what happens once the link is up and when it goes down.

#include "shelly_blu_task.h"

namespace esphome {
namespace text_sensor {
class TextSensor;
}  // namespace text_sensor

namespace shelly_blu_bridge {

// Writes the factory-reset characteristic. The device resets and drops the link with an expected status
// 19, which completes the task. DESTRUCTIVE.
class FactoryResetTask : public ShellyBluTask {
 public:
  const char *name() const override { return "factory_reset"; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;
  bool on_status_19(ShellyBluTaskHost &host) override;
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
