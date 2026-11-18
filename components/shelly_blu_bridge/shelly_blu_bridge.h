#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/core/helpers.h"
#include "esphome/components/button/button.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "shelly_blu_device.h"
#include "pairing_coordinator.h"
#include "rpc_channel.h"
#include "shelly_blu_link.h"
#include "thread_check.h"

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include <atomic>
#include <string>
#include <deque>
#include <functional>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstring>

// NimBLE forward declarations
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

// ==================== ShellyBluBridge ====================

class ShellyBluBridge : public Component, public ShellyBluLink, public RpcHost {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

  // --- Device management ---
  void register_device(ShellyBluDevice *device) {
    device->set_bridge(this);
    devices_.push_back(device);
  }

  // Called by devices when they have work to do (commands queued, pairing needed, …)
  void request_connection(ShellyBluDevice *device) override;

  // --- Global pairing ---
  // Opens a window in which the first device seen advertising pairing mode gets
  // provisioned, whichever one that is. Pressing this while a device is already in
  // pairing mode starts immediately, so both orders work: button first, or device first.
  void start_global_pairing();
  void set_pair_status_sensor(text_sensor::TextSensor *s) { pairing_.set_status_sensor(s); }

  // Fires at the end of any provisioning run, from whichever device, plus for the outcomes
  // only the bridge can see — a pairing window that expired with nothing in pairing mode,
  // for instance, never reaches a device at all. With the global pair button there is no
  // way to know in advance which device's trigger to hook, so this is the one that works.
  template<typename F> void add_on_pairing_finished_callback(F &&cb) {
    pairing_.add_on_finished_callback(std::forward<F>(cb));
  }
  // Called by devices from their own terminal paths.
  void report_pairing_finished(bool success) override;

  // Fires once when a pairing run begins, whoever started it: the global pair button (from
  // Home Assistant or a physical button) or one device's own provisioning button. Further
  // starts are ignored until the run has finished, so an indicator is not restarted when the
  // global window hands over to the device it picked.
  template<typename F> void add_on_pairing_started_callback(F &&cb) {
    pairing_.add_on_started_callback(std::forward<F>(cb));
  }
  // Called by start_global_pairing() and by devices when they begin provisioning.
  void report_pairing_started() override;

  // --- RPC transport (call from on_connected() and RPC callbacks) ---
  void send_rpc(const std::string &method, const std::string &params, RpcCallback callback = nullptr);

  // --- Generic one-shot RPC to any Shelly device ---
  // Connects to `mac` (big-endian, as written: aa:bb:cc:dd:ee:ff -> {0xaa,...}) without
  // bonding, sends one RPC, hands the raw response JSON to `callback` and disconnects.
  // Calls are queued and run one after another. `params` is a JSON object or empty.
  // `callback` gets success=false with a short reason in `result` when it did not work.
  void rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params,
                RpcCallback callback);
  // Called by ShellyBluRpcTarget.
  void on_rpc_target_connected();
  void on_rpc_target_disconnected();

  // --- Connection control ---
  void disconnect() override;
  void delete_bond(const uint8_t *mac) override;
  void request_bond_delete_on_disconnect() { pending_delete_bond_ = true; }

  // --- State access ---
  BridgeState get_state() const { return state_; }
  uint16_t get_conn_handle() const override { return conn_handle_; }
  void exchange_mtu() override { this->nimble_exchange_mtu_(); }
  uint16_t get_negotiated_mtu() const { return negotiated_mtu_; }

  // --- Simple GATT char access (for non-RPC devices, e.g. button provisioning) ---
  // Discovers a characteristic by 128-bit UUID (little-endian NimBLE byte order),
  // then writes / reads. Callbacks fire from the NimBLE task.
  // prefer_no_rsp: write using Write-Without-Response when the characteristic supports it.
  // Needed for chars that apply the value but never send a Write Response (e.g. the
  // SBRC-005B passkey char), where a Write Request would otherwise time out.
  void gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                       bool prefer_no_rsp = false) override;
  void gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb) override;
  // Reads a characteristic value with one ATT Read By Type request (no discovery), so 16-bit UUIDs
  // work too and nothing is left over that could disturb the next operation. The callback fires once,
  // from the NimBLE task, when the request has finished; success=false when nothing matched.
  // At most 255 bytes of the first match are returned.
  void gatt_read_uuid16(uint16_t uuid16, GattReadCallback cb) override;
  void gatt_read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb) override;
  struct PendingReadUuid {
    bool active = false;
    bool got = false;
    uint16_t len = 0;
    uint8_t buf[255] = {};
    GattReadCallback cb;
  } pending_read_uuid_;
  // A second operation started while the discovery of the previous one is still finishing used to
  // get that discovery's end-of-procedure event as its own "characteristic not found". The next
  // operation therefore waits (in 25 ms steps, at most ~2.5 s) until the previous discovery has ended.
  void gatt_write_char_(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                        bool prefer_no_rsp, uint8_t attempt);
  void gatt_read_char_(const uint8_t uuid128_le[16], GattReadCallback cb, uint8_t attempt);
  // True from the start of a characteristic discovery until its end-of-procedure event arrives.
  volatile bool gatt_disc_pending_ = false;

  // Returns false when the active device does not require RPC service setup.
  bool active_device_needs_rpc_channel() const {
    return !active_device_ || active_device_->needs_rpc_channel();
  }

  // State for the currently pending simple GATT operation (public so static callbacks can access it).
  struct PendingGattOp {
    bool active     = false;
    bool disc_found = false;   // characteristic handle was found; op issued
    bool disc_in_progress = false;
    bool is_write   = false;
    bool prefer_no_rsp = false;  // write via Write-Without-Response when char supports it
    GattWriteCallback          write_cb;
    GattReadCallback           read_cb;
    std::vector<uint8_t>       write_data;
  } pending_gatt_op_;

  // --- NimBLE callbacks (public — called from static C callbacks) ---
  int on_gap_event(struct ble_gap_event *event);
  void on_nimble_sync();
  void on_nimble_reset(int reason);
  void nimble_exchange_mtu_();
  void nimble_discover_services_();
  void nimble_subscribe_notifications_();
  void on_cccd_subscribed_();
  void queue_notify_(uint16_t handle, const std::string &data);

  // The mOS RPC transport and the generic RPC jobs (rpc_channel.h).
  RpcChannel &rpc() { return rpc_; }

  // Also needed by static callbacks
  void set_state_(BridgeState new_state);
  ShellyBluDevice *active_device_ = nullptr;

  // Runtime GATT handles (initialized from active device, updated by discovery)
  uint16_t current_handle_data_ = 38;
  uint16_t current_handle_rx_   = 40;
  uint16_t current_handle_cccd_ = 41;
  uint16_t current_handle_tx_   = 43;
  void set_handle_data(uint16_t h) { current_handle_data_ = h; }
  void set_handle_rx(uint16_t h)   { current_handle_rx_   = h; }
  void set_handle_cccd(uint16_t h) { current_handle_cccd_ = h; }
  void set_handle_tx(uint16_t h)   { current_handle_tx_   = h; }
  uint16_t get_handle_data() const { return current_handle_data_; }
  uint16_t get_handle_rx()   const { return current_handle_rx_;   }
  uint16_t get_handle_cccd() const { return current_handle_cccd_; }
  uint16_t get_handle_tx()   const { return current_handle_tx_;   }

 protected:
  // One handler per GAP event type; on_gap_event() only dispatches.
  int on_gap_disc_(struct ble_gap_event *event);
  int on_gap_disc_complete_(struct ble_gap_event *event);
  int on_gap_connect_(struct ble_gap_event *event);
  int on_gap_disconnect_(struct ble_gap_event *event);
  int on_gap_enc_change_(struct ble_gap_event *event);
  int on_gap_notify_rx_(struct ble_gap_event *event);
  int on_gap_repeat_pairing_(struct ble_gap_event *event);
  int on_gap_mtu_(struct ble_gap_event *event);
  int on_gap_passkey_action_(struct ble_gap_event *event);
  int on_gap_other_(struct ble_gap_event *event);

  // The steps of loop(), in the order it runs them.
  void run_pairing_() { pairing_.run(); }
  void drain_notify_queue_();
  void check_connection_health_(uint32_t now);
  void disconnect_();
  void check_idle_timeout_();
  void nimble_start_scan_();
  void nimble_connect_(ShellyBluDevice *device);
  void connect_next_in_queue_();
  void drain_adv_queue_();

  void check_rpc_timeouts_(uint32_t now) { rpc_.check_timeouts(now); }

  // --- RpcHost (what the RPC channel asks of the bridge) ---
  uint16_t host_conn_handle() const override { return conn_handle_; }
  bool host_is_connected() const override { return state_ == BridgeState::CONNECTED; }
  bool host_is_idle() const override { return state_ == BridgeState::IDLE; }
  ShellyBluDevice *host_active_device() const override { return active_device_; }
  uint16_t host_handle_tx() const override { return current_handle_tx_; }
  uint16_t host_handle_data() const override { return current_handle_data_; }
  uint16_t host_handle_rx() const override { return current_handle_rx_; }
  void host_queue_notify(uint16_t handle, const std::string &data) override { queue_notify_(handle, data); }
  void host_touch_activity() override { last_activity_ = millis(); }
  void host_set_timeout(const char *name, uint32_t ms, std::function<void()> &&fn) override {
    this->set_timeout(name, ms, std::move(fn));
  }
  void host_defer(std::function<void()> &&fn) override { this->defer(std::move(fn)); }
  void host_disconnect() override { disconnect_(); }
  void host_request_connection(ShellyBluDevice *device) override { request_connection(device); }
  void host_start_scan() override { nimble_start_scan_(); }
  void host_drop_queued(ShellyBluDevice *device) override;

  // Bond management and diagnostics
  bool check_bond_exists(const uint8_t *mac);
  void log_all_bonds();

  // NimBLE state
  uint16_t conn_handle_ = 0xFFFF;
  volatile bool nimble_synced_ = false;
  volatile bool scan_active_ = false;
  uint16_t negotiated_mtu_ = 23;
  bool pending_delete_bond_ = false;

  // Notification queue (NimBLE task → ESPHome loop). Both sides are tasks, never an ISR, so a
  // mutex is enough and lets the push allocate. loop() swaps the whole queue out under the lock
  // and works through it unlocked: device callbacks call back into the bridge.
  Mutex notify_mutex_;
  std::deque<std::pair<uint16_t, std::string>> notify_queue_;
  uint32_t notify_dropped_ = 0;  // guarded by notify_mutex_

  // BTHome queue (NimBLE task → ESPHome loop)
  // One advertisement of a configured device, as the NimBLE task saw it. loop() hands it to the device:
  // the flags, the BTHome frame, and the decision to connect all run there.
  struct PendingBtHome {
    ShellyBluDevice *device;
    BtHomeData data;
    bool     has_data  = false;  // data holds a decoded or MIC-failed BTHome frame
    bool     has_flags = false;  // the Allterco manufacturer data carried flags
    uint16_t flags     = 0;
    uint8_t  addr_type = 0;
    uint32_t seen_ms   = 0;
#ifdef SHELLY_BLU_THREAD_CHECKS
    uint32_t enq_us = 0;  // when the NimBLE task queued it, for the wait measurement
#endif
  };
  Mutex bthome_mutex_;
  std::deque<PendingBtHome> bthome_queue_;
  uint32_t bthome_dropped_ = 0;  // guarded by bthome_mutex_

  // State machine
  BridgeState state_ = BridgeState::IDLE;
  uint32_t state_entered_at_ = 0;
  uint32_t last_activity_ = 0;

  RpcChannel rpc_{*this, this};

  // The global pairing window (pairing_coordinator.h).
  PairingCoordinator pairing_;

  // Registered devices and connection management
  std::vector<ShellyBluDevice *> devices_;
  // Touched by request_connection() (loop) and connect_next_in_queue_() (also the NimBLE task, on a
  // disconnect). The lock covers the queue operations only, never a call out of the bridge.
  Mutex connection_mutex_;
  std::deque<ShellyBluDevice *> connection_queue_;
  bool connection_queue_empty_() {
    LockGuard guard(this->connection_mutex_);
    return this->connection_queue_.empty();
  }
};

// The bridge's first entity: one button for "pair whatever device is asking", instead of
// one per device. Uses the same macro as the per-device buttons so shared.py's
// register_optional_button (which calls set_button_device) works unchanged.
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluPairButton, ShellyBluBridge, start_global_pairing)

}  // namespace shelly_blu_bridge
}  // namespace esphome

#include "shelly_blu_bridge_actions.h"
