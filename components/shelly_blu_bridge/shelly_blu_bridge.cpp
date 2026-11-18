#include "shelly_blu_bridge.h"
#include "bridge_internal.h"
#include "const.h"
#include "common_format.h"
#ifdef SHELLY_BLU_THREAD_CHECKS
#include "esp_timer.h"
#endif
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include "bridge_nimble.h"

#include <cstring>


// Custom bond-store status callback: refuse to evict existing bonds when the store is
// full. This prevents ble_store_util_status_rr from silently deleting an already-paired
// TRV's bond to make room for a new one. If the store is full, pairing fails with a
// logged error instead. Fix: set CONFIG_BT_NIMBLE_MAX_BONDS >= number of TRV devices.
static int ble_store_status_no_evict(struct ble_store_status_event *event, void *arg) {
  if (event->event_code == BLE_STORE_EVENT_FULL) {
    ESP_LOGE("shelly_blu_bridge", "BLE bond store full! Pairing refused to protect existing bonds. "
             "Increase CONFIG_BT_NIMBLE_MAX_BONDS in sdkconfig.");
    return BLE_HS_ESTORE_CAP;
  }
  return 0;
}


namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// One bridge instance per ESP (NimBLE has a single host stack)
static ShellyBluBridge *g_instance = nullptr;

// ==================== State Names ====================

const char *bridge_state_to_str(BridgeState state) {
  switch (state) {
    case BridgeState::IDLE:         return "IDLE";
    case BridgeState::SCANNING:     return "SCANNING";
    case BridgeState::CONNECTING:   return "CONNECTING";
    case BridgeState::ENCRYPTING:   return "ENCRYPTING";
    case BridgeState::DISCOVERING:  return "DISCOVERING";
    case BridgeState::SUBSCRIBING:  return "SUBSCRIBING";
    case BridgeState::CONNECTED:    return "CONNECTED";
    case BridgeState::DISCONNECTING:return "DISCONNECTING";
    case BridgeState::ERROR:        return "ERROR";
    default:                        return "UNKNOWN";
  }
}

// ==================== NimBLE Host Task ====================

static void nimble_host_task(void *param) {
  ESP_LOGD(TAG, "NimBLE host task started");
  nimble_port_run();
  nimble_port_freertos_deinit();
}

// ==================== NimBLE Callbacks (static → instance) ====================

static void on_sync_cb() {
  if (g_instance) g_instance->on_nimble_sync();
}

static void on_reset_cb(int reason) {
  if (g_instance) g_instance->on_nimble_reset(reason);
}


// ==================== ESPHome Lifecycle ====================

void ShellyBluBridge::setup() {
  g_instance = this;
#ifdef SHELLY_BLU_THREAD_CHECKS
  thread_check_init();
#endif

  ESP_LOGI(TAG, "ShellyBluBridge initializing (NimBLE), %u devices registered",
           (unsigned) devices_.size());

  esp_err_t ret = nimble_port_init();
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "nimble_port_init() failed: %d", ret);
    return;
  }

  ble_hs_cfg.sync_cb  = on_sync_cb;
  ble_hs_cfg.reset_cb = on_reset_cb;

  // Security: LE Secure Connections, Bonding.
  // KEYBOARD_ONLY: we can input a passkey when the peer requires Passkey Entry (MITM).
  // sm_mitm=0: we don't require MITM ourselves, but we cooperate if the peer does.
  // This allows Shelly BLU Button (which requires MITM + passkey 526527) to bond
  // successfully, while TRV and other Just-Works devices are unaffected.
  ble_hs_cfg.sm_bonding       = 1;
  ble_hs_cfg.sm_sc            = 1;
  ble_hs_cfg.sm_mitm          = 0;
  ble_hs_cfg.sm_io_cap        = BLE_SM_IO_CAP_KEYBOARD_ONLY;
  ble_hs_cfg.sm_our_key_dist   = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

  ble_hs_cfg.store_read_cb   = ble_store_config_read;
  ble_hs_cfg.store_write_cb  = ble_store_config_write;
  ble_hs_cfg.store_delete_cb = ble_store_config_delete;
  ble_hs_cfg.store_status_cb = ble_store_status_no_evict;

  // Preferred MTU — same as real BluGwG3 gateway
  ble_att_set_preferred_mtu(500);

  nimble_port_freertos_init(nimble_host_task);
  ESP_LOGI(TAG, "NimBLE initialized, waiting for sync...");
}

// Everything a device does about an advertisement runs here, in this order: its pairing-mode flags, its
// BTHome frame, then the decision to connect. The NimBLE task only parses and queues. The lock covers one
// pop at a time and is gone before the device runs, because the device may call back into the bridge.
void ShellyBluBridge::drain_adv_queue_() {
  uint32_t dropped = 0;
  while (true) {
    PendingBtHome item;
    {
      LockGuard guard(this->bthome_mutex_);
      if (this->bthome_queue_.empty()) {
        dropped = this->bthome_dropped_;
        this->bthome_dropped_ = 0;
        break;
      }
      item = std::move(this->bthome_queue_.front());
      this->bthome_queue_.pop_front();
    }
#ifdef SHELLY_BLU_THREAD_CHECKS
    thread_check_latency((uint32_t) esp_timer_get_time() - item.enq_us);
#endif
    ShellyBluDevice *device = item.device;
    device->set_addr_type(item.addr_type);
    device->set_last_adv_seen_ms(item.seen_ms);
    if (item.has_flags)
      device->on_shelly_adv_flags(item.flags);
    if (item.has_data)
      device->on_bthome_data(item.data);
    if (this->state_ == BridgeState::IDLE || this->state_ == BridgeState::SCANNING) {
      if (device->needs_connection()) {
        ESP_LOGD(TAG, "state: device_needs_connection=true connecting=true");
        this->request_connection(device);
      }
    }
  }
  if (dropped != 0)
    ESP_LOGW(TAG, "advertisement queue overflowed, dropped %u entr%s", (unsigned) dropped, dropped == 1 ? "y" : "ies");
}

void ShellyBluBridge::start_global_pairing() {
  if (pairing_.open_window())
    this->report_pairing_started();
}

void ShellyBluBridge::report_pairing_started() { pairing_.report_started(); }

void ShellyBluBridge::report_pairing_finished(bool success) { pairing_.report_finished(success); }

// Work through the notifications the NimBLE task queued: RX_CTL lengths start a data read, data frames are RPC responses.
void ShellyBluBridge::drain_notify_queue_() {
  // Drain notification queue
  uint32_t notify_dropped = 0;
  while (true) {
    uint16_t handle;
    std::string data;
    {
      LockGuard guard(this->notify_mutex_);
      if (this->notify_queue_.empty()) {
        notify_dropped = this->notify_dropped_;
        this->notify_dropped_ = 0;
        break;
      }
      handle = std::move(this->notify_queue_.front().first);
      data   = std::move(this->notify_queue_.front().second);
      this->notify_queue_.pop_front();
    }

    ESP_LOGI(TAG, "NOTIFY handle=%d len=%d: %.120s%s",
             handle, (int) data.size(), data.c_str(), data.size() > 120 ? "..." : "");

    rpc_.on_notify(handle, data);
  }

  if (notify_dropped != 0)
    ESP_LOGW(TAG, "notify queue overflowed, dropped %u notification(s)", (unsigned) notify_dropped);
}

// Idle, connect and error-state timeouts.
void ShellyBluBridge::check_connection_health_(uint32_t now) {
  // Connect timeout
  if ((this->state_ == BridgeState::CONNECTING || this->state_ == BridgeState::ENCRYPTING ||
       this->state_ == BridgeState::DISCOVERING || this->state_ == BridgeState::SUBSCRIBING) &&
      now - this->state_entered_at_ > CONNECT_TIMEOUT_MS) {
    ESP_LOGW(TAG, "state: timeout state=%s disconnecting=true", bridge_state_to_str(this->state_));
    this->disconnect_();
  }

  // Error recovery
  if (this->state_ == BridgeState::ERROR && now - this->state_entered_at_ > 5000) {
    if (this->conn_handle_ != 0xFFFF) {
      ESP_LOGW(TAG, "Error recovery: disconnecting stale connection (handle=%d)", this->conn_handle_);
      this->disconnect_();
    } else {
      this->set_state_(BridgeState::IDLE);
      this->nimble_start_scan_();
      if (!this->connection_queue_empty_()) {
        ESP_LOGI(TAG, "Error recovery: processing queued connection request(s)");
        this->connect_next_in_queue_();
      }
    }
  }
}

void ShellyBluBridge::loop() {
#ifdef SHELLY_BLU_THREAD_CHECKS
  thread_check_tick();
  ThreadCheckLoopScope loop_scope;
#endif
  if (!this->nimble_synced_)
    return;

  // First, so a device has seen its pairing-mode flags before the pairing below starts it.
  this->drain_adv_queue_();
  SHELLY_BLU_LOOP_MARK(0);

  this->run_pairing_();

  SHELLY_BLU_LOOP_MARK(1);

  this->drain_notify_queue_();

  SHELLY_BLU_LOOP_MARK(2);
  rpc_.poll_rx_ctl();

  const uint32_t now = millis();
  this->check_rpc_timeouts_(now);

  SHELLY_BLU_LOOP_MARK(3);

  // Idle timeout
  this->check_idle_timeout_();
  SHELLY_BLU_LOOP_MARK(4);

  this->check_connection_health_(now);
}

void ShellyBluBridge::dump_config() {
  ESP_LOGCONFIG(TAG, "ShellyBluBridge (NimBLE), %u device(s):", (unsigned) devices_.size());
  for (auto *d : devices_) {
    const uint8_t *m = d->get_mac();
    ESP_LOGCONFIG(TAG, "  Device MAC: %s", format_mac(m).c_str());
  }
}

// ==================== NimBLE Sync/Reset ====================

void ShellyBluBridge::on_nimble_sync() {
  ESP_LOGD(TAG, "NimBLE synced");
  int rc = ble_hs_util_ensure_addr(0);
  if (rc != 0) {
    ESP_LOGE(TAG, "ble_hs_util_ensure_addr failed: %d", rc);
    return;
  }
  this->nimble_synced_ = true;
  
  // Log all stored bonds for diagnostics
  this->log_all_bonds();
  
  this->nimble_start_scan_();
}

void ShellyBluBridge::on_nimble_reset(int reason) {
  ESP_LOGW(TAG, "NimBLE reset (reason=%d)", reason);
  this->nimble_synced_ = false;
}

void ShellyBluBridge::host_drop_queued(ShellyBluDevice *device) {
  LockGuard guard(this->connection_mutex_);
  for (auto it = this->connection_queue_.begin(); it != this->connection_queue_.end(); ++it) {
    if (*it == device) {
      this->connection_queue_.erase(it);
      break;
    }
  }
}

void ShellyBluBridge::send_rpc(const std::string &method, const std::string &params, RpcCallback callback) {
  rpc_.send_rpc(method, params, std::move(callback));
}

void ShellyBluBridge::rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params,
                               RpcCallback callback) {
  rpc_.rpc_call(mac, method, params, std::move(callback));
}

void ShellyBluBridge::on_rpc_target_connected() { rpc_.on_target_connected(); }
void ShellyBluBridge::on_rpc_target_disconnected() { rpc_.on_target_disconnected(); }

}  // namespace esphome::shelly_blu_bridge
