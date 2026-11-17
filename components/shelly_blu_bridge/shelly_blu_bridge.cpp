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

// Global pairing: hand a device that entered pairing mode to its provisioning, and close an expired window.
void ShellyBluBridge::run_pairing_() {
  // Global pairing runs here, not in the GAP callback that spotted the device: the match
  // happens on the NimBLE task and start_provisioning() belongs on the ESPHome thread.
  this->drain_unknown_queue_();
  if (this->pending_pair_device_ != nullptr) {
    ShellyBluDevice *device = this->pending_pair_device_;
    const uint16_t model_id = this->pending_pair_model_;
    this->pending_pair_device_ = nullptr;
    const ShellyModel *model = shelly_model_by_id(model_id);
    ESP_LOGI(TAG, "pair: %s is in pairing mode%s%s", format_mac(device->get_mac()).c_str(),
             model != nullptr ? " — " : "", model != nullptr ? model->sku : "");
    this->close_pairing_window_(model != nullptr ? model->sku : "Pairing");
    device->start_provisioning();
  }
  if (this->pairing_window_open_ &&
      (int32_t) (millis() - this->pairing_window_until_ms_) >= 0) {
    ESP_LOGW(TAG, "%s", "==================================================");
    ESP_LOGE(TAG, "   ***  NOTHING ENTERED PAIRING MODE  ***");
    ESP_LOGW(TAG, "   no device advertised pairing mode within %us",
             (unsigned) (GLOBAL_PAIR_WINDOW_MS / 1000));
    // Not every model raises the flag: it is confirmed on the Button1, the Door/Window and
    // the RC Button 4, never observed on the Remote Control ZB, and untested elsewhere.
    ESP_LOGW(TAG, "   some models never advertise it — use that device's own");
    ESP_LOGW(TAG, "   provisioning button instead");
    ESP_LOGW(TAG, "%s", "==================================================");
    this->close_pairing_window_("Nothing entered pairing mode");
    // No device was ever involved, so nothing else can report this one.
    this->report_pairing_finished(false);
  }
}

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

    if (handle == this->current_handle_rx_ && data.size() == 4) {
      uint32_t resp_len = ((uint8_t)data[0] << 24) | ((uint8_t)data[1] << 16) |
                          ((uint8_t)data[2] << 8)  |  (uint8_t)data[3];
      if (this->rpc_read_in_flight_) {
        ESP_LOGD(TAG, "rx_ctl duplicate ignored (accumulating %u/%u)",
                 (unsigned) this->rx_accumulated_.size(), (unsigned) this->expected_response_len_);
      } else {
        ESP_LOGD(TAG, "rpc: rx_len=%u read_data_char=true", (unsigned) resp_len);
        this->expected_response_len_ = resp_len;
        this->rx_accumulated_.clear();
        this->rpc_read_in_flight_ = true;
        int rc = ble_gattc_read(this->conn_handle_, this->current_handle_data_,
                                gattc_read_data_cb, this);
        if (rc != 0) {
          ESP_LOGD(TAG, "DATA read start failed: %d", rc);
          this->rpc_read_in_flight_ = false;
        }
      }
    } else if (handle == this->current_handle_data_) {
      ESP_LOGD(TAG, "RX JSON (%u bytes)", (unsigned) data.size());
      this->dispatch_rpc_response_(data);
    }
  }

  if (notify_dropped != 0)
    ESP_LOGW(TAG, "notify queue overflowed, dropped %u notification(s)", (unsigned) notify_dropped);
}

// Time out the running generic RPC job and any pending RPC that never got its answer.
void ShellyBluBridge::check_rpc_timeouts_(uint32_t now) {
  // Generic RPC job: give up when it neither finishes nor fails by itself
  if (this->rpc_job_active_ && !this->rpc_timed_out_ &&
      now - this->rpc_job_started_ms_ > RPC_JOB_TIMEOUT_MS) {
    ESP_LOGW(TAG, "rpc: job timed out method=%s", this->rpc_cur_.method.c_str());
    this->rpc_timed_out_ = true;
    if (this->conn_handle_ != 0xFFFF && this->active_device_ == &this->rpc_target_) {
      // The outcome is reported when the disconnect event arrives, like every other one
      this->disconnect_();
    } else {
      this->finish_rpc_job_(this->rpc_job_seq_, false,
                            this->rpc_waiting_adv_ ? "device not seen advertising" : "timeout");
    }
  }

  // RPC timeouts
  auto it = this->pending_rpcs_.begin();
  while (it != this->pending_rpcs_.end()) {
    if (now - it->sent_at > RPC_TIMEOUT_MS) {
      ESP_LOGW(TAG, "RPC %u timed out", (unsigned) it->id);
      RpcCallback cb = std::move(it->callback);
      it = this->pending_rpcs_.erase(it);
      if (cb) cb(false, "");
    } else {
      ++it;
    }
  }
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
  this->poll_rx_ctl_();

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

}  // namespace esphome::shelly_blu_bridge
