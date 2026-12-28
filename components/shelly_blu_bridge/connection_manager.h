#pragma once

// The one connection of the bridge: the state machine, the queue of devices that want it, scanning,
// connecting, disconnecting, bonds, and the idle, connect and error timeouts. The bridge owns it and feeds
// it the GAP events it handles (set_state, conn_handle, active_device are updated from there); it asks the
// bridge, through ConnectionHost, for the two things only the bridge knows.

#include "shelly_blu_device.h"

#include "esphome/core/helpers.h"

#include <cstdint>
#include <deque>

struct ble_gap_event;

namespace esphome {
namespace shelly_blu_bridge {

enum class BridgeState {
  IDLE,
  SCANNING,
  CONNECTING,
  ENCRYPTING,
  DISCOVERING,
  SUBSCRIBING,
  CONNECTED,
  DISCONNECTING,
  ERROR,
};

const char *bridge_state_to_str(BridgeState state);

class ConnectionHost {
 public:
  virtual ~ConnectionHost() = default;
  // The GATT handles of the device about to connect become the runtime handles (discovery may change them).
  virtual void conn_load_handles(ShellyBluDevice *device) = 0;
  // An RPC call is waiting for its answer: the link must not be dropped as idle.
  virtual bool conn_has_pending_rpc() const = 0;
  // NimBLE does not know the active connection any more, but its disconnect event never arrived: do what the event
  // would have done (tell the device, reset the GATT and RPC state, go on with the queue).
  virtual void conn_link_gone() = 0;
};

using GapEventFn = int (*)(struct ble_gap_event *event, void *arg);

class ConnectionManager {
 public:
  // gap_cb/gap_arg: the GAP event callback NimBLE gets for scans and connections.
  ConnectionManager(ConnectionHost &host, GapEventFn gap_cb, void *gap_arg)
      : host_(host), gap_cb_(gap_cb), gap_arg_(gap_arg) {}

  // --- Scanning and connecting ---
  void start_scan();
  // Called by devices when they have work to do. Connects at once when idle, otherwise queues.
  // A device with connects_when_heard() is left to on_device_heard().
  void request_connection(ShellyBluDevice *device);
  // An advertisement of this device has arrived: connect if it needs that and nothing else is going on.
  void on_device_heard(ShellyBluDevice *device);
  // The connection attempt ran out of time (BLE_HS_ETIMEOUT). True for a device with connects_when_heard(): that is no
  // error. A missed first attempt is followed by a second one (connect_retry_ms()), unless another device is waiting;
  // after that the bridge scans and tries again at the next advertisement.
  bool on_connect_timeout();
  void connect_next();
  bool queue_empty() {
    LockGuard guard(this->mutex_);
    return this->queue_.empty();
  }
  // Takes a device that never got to connect out of the queue.
  void drop_queued(ShellyBluDevice *device);

  // --- State ---
  void set_state(BridgeState new_state);
  // Asks for the disconnect; the GAP event ends it. Safe from any thread.
  void disconnect();
  // The disconnect event has arrived: the handle is gone. From here on disconnect() leaves the state alone.
  void on_link_down();
  bool is_connected_to_device() const { return this->conn_handle != 0xFFFF; }

  // --- Bonds ---
  void delete_bond(const uint8_t *mac);
  bool check_bond_exists(const uint8_t *mac);
  void log_all_bonds();

  // --- Timeouts, from loop() ---
  void check_idle_timeout();
  // Connect and disconnect timeouts, error recovery, and a state that claims a link there is none of.
  void check_health(uint32_t now);

  // --- Public state (the GAP handlers and the static NimBLE callbacks work on it) ---
  BridgeState state{BridgeState::IDLE};
  uint32_t state_entered_at{0};
  uint32_t last_activity{0};
  uint16_t conn_handle{0xFFFF};
  ShellyBluDevice *active_device{nullptr};
  volatile bool scan_active{false};
  bool pending_delete_bond{false};
  uint16_t negotiated_mtu{23};

 protected:
  void enqueue_(ShellyBluDevice *device);
  void connect_(ShellyBluDevice *device, int32_t attempt_ms);
  void check_missing_link_(uint32_t now);

  ConnectionHost &host_;
  uint32_t last_scan_check_{0};
  bool retrying_{false};  // the running attempt is the second one
  bool link_missing_{false};
  uint32_t link_missing_since_{0};
  GapEventFn gap_cb_;
  void *gap_arg_;

  // Touched by request_connection() (loop) and connect_next() (also the NimBLE task, on a disconnect). The
  // lock covers the queue operations only, never a call out of the manager.
  Mutex mutex_;
  // disconnect() (loop) checks the handle and sets DISCONNECTING, on_link_down() (NimBLE task) clears the handle. As
  // one step each: a link that went down in between used to leave the state on DISCONNECTING for good.
  Mutex link_mutex_;
  std::deque<ShellyBluDevice *> queue_;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
