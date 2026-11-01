#include "shelly_blu_bridge.h"
#include "const.h"
#include "common_format.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

// NimBLE includes
#include "host/ble_att.h"
#include "host/ble_hs.h"
#include "host/ble_hs_id.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "store/config/ble_store_config.h"

#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// Scanning, connecting, connection queue, state machine, bonds and idle handling.

static int gap_event_cb(struct ble_gap_event *event, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  return bridge->on_gap_event(event);
}

// ==================== Scanning ====================

void ShellyBluBridge::nimble_start_scan_() {
  if (this->scan_active_)
    return;

  struct ble_gap_disc_params disc_params = {};
  disc_params.itvl             = 0x0140;  // 200ms
  disc_params.window           = 0x00A0;  // 100ms
  disc_params.filter_policy    = 0;
  disc_params.limited          = 0;
  disc_params.passive          = 0;
  disc_params.filter_duplicates = 0;

  int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &disc_params, gap_event_cb, this);
  if (rc == 0) {
    this->scan_active_ = true;
    ESP_LOGD(TAG, "Scan started");
  } else {
    ESP_LOGE(TAG, "Scan start failed: %d", rc);
  }
}

// ==================== Connection ====================

void ShellyBluBridge::nimble_connect_(ShellyBluDevice *device) {
  uint32_t connect_start = millis();
  
  ble_gap_disc_cancel();
  this->scan_active_ = false;
  
  if (this->conn_handle_ != 0xFFFF) {
    ESP_LOGW(TAG, "Already connected (handle=%d), skipping", this->conn_handle_);
    return;
  }

  // Load handles from the device (may be overwritten by discovery later)
  this->current_handle_data_ = device->get_handle_data();
  this->current_handle_rx_   = device->get_handle_rx();
  this->current_handle_cccd_ = device->get_handle_cccd();
  this->current_handle_tx_   = device->get_handle_tx();

  ble_addr_t addr;
  addr.type = device->get_addr_type();
  memcpy(addr.val, device->get_mac(), 6);

  struct ble_gap_conn_params conn_params = {};
  conn_params.scan_itvl          = 0x0010;
  conn_params.scan_window        = 0x0010;
  conn_params.itvl_min           = 12;
  conn_params.itvl_max           = 24;
  conn_params.latency            = 0;
  conn_params.supervision_timeout = 500;
  conn_params.min_ce_len         = 0;
  conn_params.max_ce_len         = 0;

  const uint8_t *m = device->get_mac();
  
  // Check bond status BEFORE connection attempt
  bool has_bond = this->check_bond_exists(m);
  ESP_LOGD(TAG, "state: bond_check mac=%s bonded=%s",
           format_mac(m).c_str(), has_bond ? "yes" : "no");
  
  // Skip this warning during an active bonding flow: a fresh bond was just deleted
  // and a new one is about to be created via MITM, so "no bond yet" is expected.
  if (!has_bond && device->needs_encryption() && !device->is_bonding()) {
    ESP_LOGW(TAG, "announce: pairing: failed reason=bond_missing_for_encryption");
    ESP_LOGW(TAG, "announce: action_required: trigger_provisioning_in_ha");
  }

  ESP_LOGD(TAG, "timing: nimble_connect_start_ms=%u", (unsigned) connect_start);
  ESP_LOGD(TAG, "ble: conn_params scan_itvl=0x%04X scan_window=0x%04X",
           conn_params.scan_itvl, conn_params.scan_window);
  ESP_LOGD(TAG, "ble: conn_params itvl_min=0x%04X itvl_max=0x%04X latency=%d supervision_timeout=%d",
           conn_params.itvl_min, conn_params.itvl_max,
           conn_params.latency, conn_params.supervision_timeout);
  ESP_LOGI(TAG, "announce: connect: requested mac=%s addr_type=%u",
           format_mac(m).c_str(), (unsigned) addr.type);
  this->set_state_(BridgeState::CONNECTING);

  uint8_t own_addr_type = BLE_OWN_ADDR_PUBLIC;
  if (device->use_random_own_addr()) {
    ble_addr_t rnd;
    int rr = ble_hs_id_gen_rnd(0, &rnd);  // static random
    if (rr == 0)
      rr = ble_hs_id_set_rnd(rnd.val);
    if (rr == 0) {
      own_addr_type = BLE_OWN_ADDR_RANDOM;
      ESP_LOGD(TAG, "ble: own_addr random=%s", format_mac(rnd.val).c_str());
    } else {
      ESP_LOGW(TAG, "ble: random own address failed rc=%d, using public", rr);
    }
  }
  int rc = ble_gap_connect(own_addr_type, &addr, 10000, &conn_params, gap_event_cb, this);
  
  uint32_t connect_end = millis();
  ESP_LOGD(TAG, "timing: ble_gap_connect rc=%d elapsed_ms=%u", rc, (unsigned) (connect_end - connect_start));
  
  if (rc != 0) {
    const char *error_str = "Unknown error";
    switch (rc) {
      case 1: error_str = "Already connecting"; break;  // BLE_HS_EALREADY
      case 2: error_str = "Invalid parameters"; break;  // BLE_HS_EINVAL
      case 11: error_str = "NimBLE not synced"; break; // BLE_HS_ENOTSYNCED
      case 4: error_str = "Busy"; break;                // BLE_HS_EBUSY
      case 14: error_str = "Already connected"; break;  // BLE_HS_EDONE
    }
    ESP_LOGE(TAG, "ble_gap_connect failed: rc=%d (%s), scan_active=%d state=%s",
             rc, error_str, (int)this->scan_active_, bridge_state_to_str(this->state_));
    this->set_state_(BridgeState::ERROR);
    this->nimble_start_scan_();
  }
}

void ShellyBluBridge::request_connection(ShellyBluDevice *device) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::request_connection");
  uint32_t request_start = millis();
  
  // Already connected/connecting to this device — it can send immediately via loop()
  if (active_device_ == device &&
      (state_ == BridgeState::CONNECTED   || state_ == BridgeState::CONNECTING ||
       state_ == BridgeState::ENCRYPTING  || state_ == BridgeState::DISCOVERING ||
       state_ == BridgeState::SUBSCRIBING)) {
        ESP_LOGD("-> ShellyBluBridge <-","Return Status == %s",bridge_state_to_str(state_));
    return;
  }
  // Already in queue? Check and add under one lock.
  bool already_queued = false;
  {
    LockGuard guard(this->connection_mutex_);
    for (auto *d : connection_queue_) {
      if (d == device) {
        already_queued = true;
        break;
      }
    }
    if (!already_queued)
      connection_queue_.push_back(device);
  }
  if (already_queued) {
    ESP_LOGD(TAG, "Device already in queue (state=%s)", bridge_state_to_str(this->state_));
    // Queue entry exists but bridge is currently idle/scanning: kick queue processing.
    if (this->state_ == BridgeState::IDLE || this->state_ == BridgeState::SCANNING) {
      ESP_LOGI(TAG, "Queue contains pending device while idle/scanning, connecting now");
      this->connect_next_in_queue_();
    }
    return;
  }

  const uint8_t *m = device->get_mac();
  ESP_LOGD(TAG, "timing: request_connection ms=%u mac=%s",
           (unsigned) request_start, format_mac(m).c_str());

  // Start immediately if idle
  if (state_ == BridgeState::IDLE || state_ == BridgeState::SCANNING)
    this->connect_next_in_queue_();
}

void ShellyBluBridge::connect_next_in_queue_() {
  ShellyBluDevice *next = nullptr;
  {
    LockGuard guard(this->connection_mutex_);
    if (!connection_queue_.empty()) {
      next = connection_queue_.front();
      connection_queue_.pop_front();
    }
  }
  if (next == nullptr) {
    this->set_state_(BridgeState::IDLE);
    this->nimble_start_scan_();
    return;
  }
  active_device_ = next;
  this->nimble_connect_(active_device_);
}

// ==================== State Machine ====================

void ShellyBluBridge::set_state_(BridgeState new_state) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::set_state_");
  if (this->state_ != new_state) {
    ESP_LOGD(TAG, "state: transition %s -> %s",
             bridge_state_to_str(this->state_), bridge_state_to_str(new_state));
    this->state_           = new_state;
    this->state_entered_at_ = millis();
    if (new_state == BridgeState::CONNECTED)
      this->last_activity_ = millis();
  }
}

void ShellyBluBridge::disconnect() {
  this->disconnect_();
}

void ShellyBluBridge::disconnect_() {
  if (this->conn_handle_ == 0xFFFF) return;
  ESP_LOGD(TAG, "Disconnecting...");
  this->set_state_(BridgeState::DISCONNECTING);
  ble_gap_terminate(this->conn_handle_, BLE_ERR_REM_USER_CONN_TERM);
}

void ShellyBluBridge::delete_bond(const uint8_t *mac) {
  ble_addr_t addr;
  addr.type = BLE_ADDR_PUBLIC;
  memcpy(addr.val, mac, 6);
  int rc = ble_store_util_delete_peer(&addr);
  if (rc == 0)
    ESP_LOGI(TAG, "Bond deleted");
  else
    ESP_LOGD(TAG, "No bond to delete (rc=%d)", rc);
}

bool ShellyBluBridge::check_bond_exists(const uint8_t *mac) {
  ble_addr_t addr;
  addr.type = BLE_ADDR_PUBLIC;
  memcpy(addr.val, mac, 6);
  
  // Check if we have security keys stored for this peer
  union ble_store_key key;
  union ble_store_value val;
  
  memset(&key, 0, sizeof(key));
  key.sec.peer_addr = addr;
  
  int rc = ble_store_read(BLE_STORE_OBJ_TYPE_OUR_SEC, &key, &val);
  return (rc == 0);
}

void ShellyBluBridge::log_all_bonds() {
  ESP_LOGI(TAG, "announce: bond_list: requested");
  
  // Use CONFIG_BT_NIMBLE_MAX_BONDS from SDK config (set to 10 in YAML)
  // NimBLE provides MYNEWT_VAL(BLE_STORE_MAX_BONDS) macro which maps to this
  const int max_bonds = MYNEWT_VAL(BLE_STORE_MAX_BONDS);
  ble_addr_t peer_id_addrs[max_bonds];
  int num_peers;
  
  int rc = ble_store_util_bonded_peers(peer_id_addrs, &num_peers, max_bonds);
  
  if (rc != 0) {
    ESP_LOGE(TAG, "announce: bond_list: failed reason=read_error rc=%d", rc);
    return;
  }

  ESP_LOGI(TAG, "announce: bond_list: total=%d capacity=%d",
           num_peers, max_bonds);

  if (num_peers == 0) {
    ESP_LOGW(TAG, "announce: bond_list: empty");
    ESP_LOGW(TAG, "announce: action_required: run_provisioning_for_devices");
  } else {
    for (int i = 0; i < num_peers; i++) {
      ESP_LOGI(TAG, "bond_list: entry index=%d mac=%s type=%d",
               i + 1,
               format_mac(peer_id_addrs[i].val).c_str(),
               peer_id_addrs[i].type);
    }
  }
}

void ShellyBluBridge::check_idle_timeout_() {
  if (this->state_ != BridgeState::CONNECTED) return;
  if (!this->pending_rpcs_.empty()) return;
  if (this->active_device_ && this->active_device_->needs_connection()) return;
  if (millis() - this->last_activity_ > IDLE_DISCONNECT_MS) {
    ESP_LOGD(TAG, "Idle timeout, disconnecting");
    this->disconnect_();
  }
}

}  // namespace esphome::shelly_blu_bridge
