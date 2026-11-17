#pragma once

// Base of every Shelly BLU device that advertises BTHome and has jobs that need a connection. It owns
// the task runner and is the host its tasks talk to. ShellyBluButton derives from it while its flows
// move into tasks, one at a time; the models move over to this class directly at the end.

#include "esphome/core/component.h"
#include "shelly_blu_device.h"
#include "shelly_blu_task.h"

namespace esphome {
namespace shelly_blu_bridge {

class ShellyBluBtHomeDevice : public ShellyBluDevice, public ShellyBluTaskHost, public Component {
 public:
  ShellyBluBtHomeDevice() : runner_(*this) {}

  // --- ShellyBluTaskHost ---
  ShellyBluLink &link() override;
  void task_set_timeout(const char *name, uint32_t ms, std::function<void()> &&fn) override {
    this->set_timeout(name, ms, std::move(fn));
  }
  void task_cancel_timeout(const char *name) override { this->cancel_timeout(name); }
  void task_done(ShellyBluTask *task, bool ok) override { this->runner_.finish(task); }
  void task_finish(ShellyBluTask *task, const char *result) override { this->runner_.finish(task); }
  void task_settings_changed() override {}
  bool task_active(const ShellyBluTask *task) const override { return this->runner_.active() == task; }
  bool task_requires_encryption() const override { return false; }

 protected:
  ShellyBluTaskRunner runner_;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
