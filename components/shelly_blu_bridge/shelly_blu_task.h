#pragma once

// A task is one job that needs a connection to the device: provisioning, switching the beacon,
// reading the device info, a factory reset. It replaces the phase enums and the if/else chains in
// ShellyBluButton::on_connected() / on_disconnected(): the device keeps at most one active task and
// asks it the questions the bridge asks the device (needs a connection? encryption?), and passes
// connect and disconnect on to it.
//
// A task talks to the device only through ShellyBluTaskHost and to the BLE side only through
// ShellyBluLink, which makes it testable on a host.

#include "shelly_blu_link.h"

#include <cstdint>
#include <functional>

namespace esphome {
namespace shelly_blu_bridge {

class ShellyBluTask;

// What a task may ask of the device that runs it.
class ShellyBluTaskHost {
 public:
  virtual ~ShellyBluTaskHost() = default;
  virtual ShellyBluLink &link() = 0;
  // Component::set_timeout / cancel_timeout of the device. Timers are named, so a task can cancel
  // what it set.
  virtual void task_set_timeout(const char *name, uint32_t ms, std::function<void()> &&fn) = 0;
  virtual void task_cancel_timeout(const char *name) = 0;
  // Runs `fn` in loop(). A task is called from the NimBLE task as well (every GATT callback, most connects and
  // disconnects), and publishing an entity is only allowed in loop(): publish through this, never directly.
  virtual void task_defer(std::function<void()> &&fn) = 0;
  // Ends `task` without a word. Always the last thing a task does for itself: the device is free for
  // the next one.
  virtual void task_done(ShellyBluTask *task, bool ok) = 0;
  // True while `task` is the device's active one (a timer set by a task checks it).
  virtual bool task_active(const ShellyBluTask *task) const = 0;
  // True when the device only wants the device info read on an encrypted link (a model decides).
  virtual bool task_requires_encryption() const = 0;
  // A setting the device caches (buzzer or beacon state) changed: persist it. Safe from any thread.
  virtual void task_settings_changed() = 0;
  // The device took the factory reset: it is back on its factory PIN, so a remembered passkey is wrong now.
  virtual void task_device_reset() {}
  // Ends `task` and has the device announce the result to the user (the "done" line and the status
  // sensor going back to idle).
  virtual void task_finish(ShellyBluTask *task, const char *result) = 0;
  // Ends `task` because it could not do its job (no connection came up, the device refused): the user
  // hears "NOT APPLIED" with the reason and a hint instead of "done".
  virtual void task_fail(ShellyBluTask *task, const char *reason, const char *hint) { this->task_finish(task, "failed"); }
};

class ShellyBluTask {
 public:
  virtual ~ShellyBluTask() = default;

  // Short name for logs ("factory_reset", "beacon", "provisioning").
  virtual const char *name() const = 0;

  // True when the device only accepts this job after the user pressed its button: the runner waits for
  // that press, passively, before it asks for a connection.
  virtual bool needs_press_gate() const { return false; }
  // True while the task is not ready to connect yet (a settle time after a reboot, a pairing-mode wait).
  virtual bool ready_to_connect() const { return true; }
  virtual bool needs_encryption() const { return false; }

  // The task became the active one (before the press gate and the connection).
  virtual void on_start(ShellyBluTaskHost &host) {}
  // The link is up (and encrypted when needs_encryption()). Do the work, then call host.task_done().
  virtual void on_connected(ShellyBluTaskHost &host) = 0;
  // The link went down. `expected` is true when the task itself asked for it or announced it.
  virtual void on_disconnected(ShellyBluTaskHost &host, bool expected) {}
  // The device dropped the link with status 19 (0x13). Return true when that was expected.
  virtual bool on_status_19(ShellyBluTaskHost &host) { return false; }
};

// Holds the one active task of a device and forwards the bridge's questions to it.
class ShellyBluTaskRunner {
 public:
  explicit ShellyBluTaskRunner(ShellyBluTaskHost &host) : host_(host) {}

  bool busy() const { return this->active_ != nullptr; }
  ShellyBluTask *active() const { return this->active_; }

  // Makes `task` the active one. Returns false, and changes nothing, while another task runs.
  bool start(ShellyBluTask *task) {
    if (this->active_ != nullptr || task == nullptr)
      return false;
    this->active_ = task;
    this->waiting_for_press_ = task->needs_press_gate();
    task->on_start(this->host_);
    return true;
  }

  // The press the gate waits for has arrived: the task may connect now.
  void press_received() { this->waiting_for_press_ = false; }
  bool waiting_for_press() const { return this->waiting_for_press_; }

  bool needs_connection() const {
    return this->active_ != nullptr && !this->waiting_for_press_ && this->active_->ready_to_connect();
  }
  bool needs_encryption() const { return this->active_ != nullptr && this->active_->needs_encryption(); }

  void on_connected() {
    if (this->active_ != nullptr)
      this->active_->on_connected(this->host_);
  }
  void on_disconnected(bool expected) {
    if (this->active_ != nullptr)
      this->active_->on_disconnected(this->host_, expected);
  }
  bool on_status_19() { return this->active_ != nullptr && this->active_->on_status_19(this->host_); }

  // Called by the host's task_done().
  void finish(ShellyBluTask *task) {
    if (this->active_ == task) {
      this->active_ = nullptr;
      this->waiting_for_press_ = false;
    }
  }

 protected:
  ShellyBluTaskHost &host_;
  ShellyBluTask *active_{nullptr};
  bool waiting_for_press_{false};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
