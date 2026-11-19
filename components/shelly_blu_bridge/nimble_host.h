#pragma once

// The NimBLE host stack: its start-up, its security and bond-store policy, and its sync/reset callbacks.
// The bridge owns one and gets told, through NimbleHostListener, when the stack is ready (or gone again).
// There is a single NimBLE host per ESP, so there is a single NimbleHost.

namespace esphome {
namespace shelly_blu_bridge {

class NimbleHostListener {
 public:
  virtual ~NimbleHostListener() = default;
  // The host synced and has an address: scanning and connecting may start. Runs on the NimBLE task.
  virtual void on_nimble_synced() = 0;
  // The host reset (reason is a BLE_HS_ERR_* code). Runs on the NimBLE task.
  virtual void on_nimble_reset(int reason) = 0;
};

class NimbleHost {
 public:
  explicit NimbleHost(NimbleHostListener &listener) : listener_(listener) {}

  // Initialises the port, configures security, and starts the host task. Returns false when NimBLE could not
  // be initialised; sync follows asynchronously.
  bool start();

  // True between a sync and the next reset. Read from the ESPHome loop, written by the NimBLE task.
  bool synced() const { return this->synced_; }

  // The static NimBLE callbacks land here.
  void handle_sync();
  void handle_reset(int reason);

 protected:
  NimbleHostListener &listener_;
  volatile bool synced_{false};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
