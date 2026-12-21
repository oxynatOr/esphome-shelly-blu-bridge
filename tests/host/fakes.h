// Fakes for host tests of the tasks: a link that records what it was asked and lets the test answer, a
// timer table driven by a clock the test moves, and a host that records everything a task announces.
#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "../../components/shelly_blu_bridge/shelly_blu_link.h"
#include "../../components/shelly_blu_bridge/shelly_blu_provisioning_task.h"
#include "../../components/shelly_blu_bridge/shelly_blu_task.h"

namespace esphome {
namespace shelly_blu_bridge {
namespace host_test {

inline void set_clock(uint32_t ms) { host_test_clock() = ms; }

// A device with nothing in it but its MAC.
class FakeDevice : public ShellyBluDevice {
 public:
  FakeDevice() { this->set_mac_address(0xAA, 0xBB, 0xCC, 0x00, 0x20, 0x01); }
};

// Named timers, fired by advance() in the order they fall due.
class FakeTimers {
 public:
  void set(const char *name, uint32_t ms, std::function<void()> &&fn) {
    this->timers_[name] = Timer{millis() + ms, std::move(fn)};
  }
  void cancel(const char *name) { this->timers_.erase(name); }
  bool has(const char *name) const { return this->timers_.count(name) != 0; }
  size_t size() const { return this->timers_.size(); }

  // Moves the clock by `ms`, running every timer that falls due on the way (also ones that a firing timer
  // sets for a time inside the window).
  void advance(uint32_t ms) {
    const uint32_t target = millis() + ms;
    while (true) {
      auto best = this->timers_.end();
      for (auto it = this->timers_.begin(); it != this->timers_.end(); ++it) {
        if ((int32_t) (it->second.due - target) <= 0 &&
            (best == this->timers_.end() || (int32_t) (it->second.due - best->second.due) < 0))
          best = it;
      }
      if (best == this->timers_.end())
        break;
      if ((int32_t) (best->second.due - millis()) > 0)
        set_clock(best->second.due);
      std::function<void()> fn = std::move(best->second.fn);
      this->timers_.erase(best);
      fn();
    }
    set_clock(target);
  }

 protected:
  struct Timer {
    uint32_t due;
    std::function<void()> fn;
  };
  std::map<std::string, Timer> timers_;
};

// Records every request; reads and writes wait for the test to answer them.
class FakeLink : public ShellyBluLink {
 public:
  std::vector<std::string> events;
  int count(const char *event) const { return (int) std::count(this->events.begin(), this->events.end(), event); }

  // The last write (UUID, payload, mode) and the callback that waits for its answer.
  std::vector<uint8_t> write_uuid;
  std::vector<uint8_t> write_data;
  bool write_no_rsp{false};
  GattWriteCallback write_cb;
  std::vector<uint8_t> read_uuid;
  GattReadCallback read_cb;

  void finish_write(bool ok) {
    GattWriteCallback cb = std::move(this->write_cb);
    this->write_cb = nullptr;
    if (cb)
      cb(ok);
  }
  void finish_read(bool ok, const std::vector<uint8_t> &data) {
    GattReadCallback cb = std::move(this->read_cb);
    this->read_cb = nullptr;
    if (cb)
      cb(ok, ok ? data.data() : nullptr, (uint16_t) data.size());
  }

  void request_connection(ShellyBluDevice *) override { this->events.push_back("request_connection"); }
  void disconnect() override { this->events.push_back("disconnect"); }
  void delete_bond(const uint8_t *) override { this->events.push_back("delete_bond"); }
  void gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                       bool prefer_no_rsp = false) override {
    this->events.push_back("write");
    this->write_uuid.assign(uuid128_le, uuid128_le + 16);
    this->write_data.assign(data, data + len);
    this->write_no_rsp = prefer_no_rsp;
    this->write_cb = std::move(cb);
  }
  void gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb) override {
    this->events.push_back("read");
    this->read_uuid.assign(uuid128_le, uuid128_le + 16);
    this->read_cb = std::move(cb);
  }
  void gatt_read_uuid16(uint16_t, GattReadCallback cb) override { this->read_cb = std::move(cb); }
  void gatt_read_uuid128(const uint8_t *, GattReadCallback cb) override { this->read_cb = std::move(cb); }
  void report_pairing_started() override { this->events.push_back("pairing_started"); }
  void report_pairing_finished(bool success) override {
    this->events.push_back(success ? "pairing_finished:ok" : "pairing_finished:failed");
  }
  uint16_t get_conn_handle() const override { return 1; }
  void exchange_mtu() override {}
};

// Both sides of the device a provisioning task talks to, in one object.
class FakeHost : public ShellyBluTaskHost, public ProvisioningHost {
 public:
  FakeHost(FakeLink &link, FakeTimers &timers, FakeDevice &device) : link_(link), timers_(timers), device_(device) {}

  ProvisioningProfile profile_data;
  uint32_t passkey_value{123456};
  uint32_t ble_passkey_value{388953};
  uint32_t adv_seen_ms{0};
  uint8_t pending_step{0};
  const char *hint{"hold its button until pairing mode starts, then try again"};

  // What the task said.
  std::vector<std::string> said;  // "step:N", "action:<headline>:<step>", "abort:<reason>|<hint>", "status:...", ...
  std::vector<uint8_t> stored_key;
  uint32_t remembered{0};
  int pairing_finished_calls{0};
  bool last_success{false};
  std::string abort_reason;
  std::string abort_hint;
  uint8_t abort_step{0};

  bool said_has(const std::string &s) const { return std::find(said.begin(), said.end(), s) != said.end(); }
  bool said_has_prefix(const std::string &p) const {
    for (const auto &s : said)
      if (s.compare(0, p.size(), p) == 0)
        return true;
    return false;
  }
  std::string last_status() const {
    for (auto it = said.rbegin(); it != said.rend(); ++it)
      if (it->compare(0, 7, "status:") == 0)
        return it->substr(7);
    return "";
  }

  // --- ShellyBluTaskHost ---
  ShellyBluLink &link() override { return link_; }
  void task_set_timeout(const char *name, uint32_t ms, std::function<void()> &&fn) override {
    timers_.set(name, ms, std::move(fn));
  }
  void task_cancel_timeout(const char *name) override { timers_.cancel(name); }
  // Held back until the test calls run_deferred(), which stands for the next loop().
  void task_defer(std::function<void()> &&fn) override { deferred.push_back(std::move(fn)); }
  std::vector<std::function<void()>> deferred;
  void run_deferred() {
    std::vector<std::function<void()>> todo;
    todo.swap(deferred);
    for (auto &fn : todo)
      fn();
  }
  void task_done(ShellyBluTask *, bool) override {}
  bool task_active(const ShellyBluTask *) const override { return true; }
  bool task_requires_encryption() const override { return false; }
  int settings_changed{0};
  void task_settings_changed() override { settings_changed++; }
  std::vector<std::string> finished;
  void task_finish(ShellyBluTask *task, const char *result) override {
    finished.push_back(std::string(task->name()) + ":" + result);
  }

  // --- ProvisioningHost ---
  const ProvisioningProfile &profile() const override { return profile_data; }
  ShellyBluDevice *device() override { return &device_; }
  const uint8_t *mac() const override { return device_.get_mac(); }
  uint32_t last_adv_seen_ms() const override { return adv_seen_ms; }
  uint8_t addr_type() const override { return 0; }
  uint32_t passkey() const override { return passkey_value; }
  uint32_t ble_passkey() const override { return ble_passkey_value; }
  void store_key(const uint8_t *key16) override { stored_key.assign(key16, key16 + 16); }
  // true: this model carries the run on after the key read, as the Button Tough 1 does with key rotation.
  bool takes_over_after_key{false};
  std::vector<uint8_t> handed_over_key;
  bool continue_after_key(const uint8_t *key16) override {
    if (takes_over_after_key)
      handed_over_key.assign(key16, key16 + 16);
    return takes_over_after_key;
  }
  void remember_passkey(uint32_t p) override { remembered = p; }
  void announce_step(uint8_t step, const char *detail) override {
    said.push_back("step:" + std::to_string(step) + (detail != nullptr ? std::string(":") + detail : ""));
  }
  void announce_action(const char *headline, const char *, const char *, const char *, uint32_t,
                       uint8_t step) override {
    said.push_back(std::string("action:") + headline + ":" + std::to_string(step));
    pending_step = step;
  }
  void announce_instructions() override { said.push_back("instructions"); }
  void action_done(const char *what) override { said.push_back(std::string("action_done:") + what); }
  void cancel_action_reminder() override {}
  uint8_t pending_action_step() const override { return pending_step; }
  void announce_abort(const char *, uint8_t step, const char *reason, const char *h) override {
    abort_reason = reason;
    abort_hint = h != nullptr ? h : "";
    abort_step = step;
    said.push_back(std::string("abort:") + reason);
  }
  void announce_done() override { said.push_back("done"); }
  void announce_done_without_key() override { said.push_back("done_without_key"); }
  void publish_status(const char *status) override { said.push_back(std::string("status:") + status); }
  const char *pairing_mode_hint() const override { return hint; }
  void clear_config_press_wait() override {}
  void notify_pairing_finished(bool success) override {
    pairing_finished_calls++;
    last_success = success;
  }

 protected:
  FakeLink &link_;
  FakeTimers &timers_;
  FakeDevice &device_;
};

// A task with its fakes, wired up.
struct Rig {
  FakeLink link;
  FakeTimers timers;
  FakeDevice device;
  FakeHost host{link, timers, device};
  ProvisioningTask task{host, host};

  Rig() { set_clock(1000); }  // not 0: a timestamp of 0 means "never" in the task
};

}  // namespace host_test
}  // namespace shelly_blu_bridge
}  // namespace esphome
