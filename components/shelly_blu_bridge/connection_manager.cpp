#include "connection_manager.h"
#include "const.h"
#include "common_format.h"
#include "thread_check.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include "nimble_includes.h"

#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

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

// ==================== Scanning ====================

void ConnectionManager::start_scan() {
  if (this->scan_active)
    return;

  struct ble_gap_disc_params disc_params = {};
  disc_params.itvl = 0x0140;   // 200ms
  disc_params.window = 0x00A0;  // 100ms
  disc_params.filter_policy = 0;
  disc_params.limited = 0;
  disc_params.passive = 0;
  disc_params.filter_duplicates = 0;

  int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &disc_params, this->gap_cb_, this->gap_arg_);
  if (rc == 0) {
    this->scan_active = true;
    ESP_LOGD(TAG, "Scan started");
  } else if (rc == BLE_HS_EALREADY) {
    // The controller is scanning already (our flag was out of step): nothing to start, nothing to report.
    this->scan_active = true;
    ESP_LOGD(TAG, "Scan already running");
  } else {
    ESP_LOGE(TAG, "Scan start failed: %d", rc);
  }
}

// ==================== Connection ====================

void ConnectionManager::connect_(ShellyBluDevice *device, int32_t attempt_ms) {
  uint32_t connect_start = millis();

  // Checked first: the scan must keep running when nothing is going to connect.
  if (this->conn_handle != 0xFFFF) {
    ESP_LOGW(TAG, "Already connected (handle=%d), skipping", this->conn_handle);
    return;
  }

  ble_gap_disc_cancel();
  this->scan_active = false;

  // Load handles from the device (may be overwritten by discovery later)
  this->host_.conn_load_handles(device);

  ble_addr_t addr;
  addr.type = device->get_addr_type();
  memcpy(addr.val, device->get_mac(), 6);

  struct ble_gap_conn_params conn_params = {};
  conn_params.scan_itvl = 0x0010;
  conn_params.scan_window = 0x0010;
  conn_params.itvl_min = 12;
  conn_params.itvl_max = 24;
  conn_params.latency = 0;
  conn_params.supervision_timeout = 500;
  conn_params.min_ce_len = 0;
  conn_params.max_ce_len = 0;

  const uint8_t *m = device->get_mac();

  // Check bond status BEFORE connection attempt
  bool has_bond = this->check_bond_exists(m);
  ESP_LOGD(TAG, "state: bond_check mac=%s bonded=%s", format_mac(m).c_str(), has_bond ? "yes" : "no");

  // Skip this warning during an active bonding flow: a fresh bond was just deleted
  // and a new one is about to be created via MITM, so "no bond yet" is expected.
  if (!has_bond && device->needs_encryption() && !device->is_bonding()) {
    ESP_LOGW(TAG, "announce: pairing: failed reason=bond_missing_for_encryption");
    ESP_LOGW(TAG, "announce: action_required: trigger_provisioning_in_ha");
  }

  ESP_LOGD(TAG, "timing: nimble_connect_start_ms=%u", (unsigned) connect_start);
  ESP_LOGD(TAG, "ble: conn_params scan_itvl=0x%04X scan_window=0x%04X", conn_params.scan_itvl,
           conn_params.scan_window);
  ESP_LOGD(TAG, "ble: conn_params itvl_min=0x%04X itvl_max=0x%04X latency=%d supervision_timeout=%d",
           conn_params.itvl_min, conn_params.itvl_max, conn_params.latency, conn_params.supervision_timeout);
  ESP_LOGI(TAG, "announce: connect: requested mac=%s addr_type=%u", format_mac(m).c_str(), (unsigned) addr.type);
  this->set_state(BridgeState::CONNECTING);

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
  int rc = ble_gap_connect(own_addr_type, &addr, attempt_ms, &conn_params, this->gap_cb_, this->gap_arg_);

  uint32_t connect_end = millis();
  ESP_LOGD(TAG, "timing: ble_gap_connect rc=%d elapsed_ms=%u", rc, (unsigned) (connect_end - connect_start));

  if (rc != 0) {
    const char *error_str = "Unknown error";
    switch (rc) {
      case BLE_HS_EALREADY: error_str = "Already connecting"; break;
      case BLE_HS_EINVAL: error_str = "Invalid parameters"; break;
      case BLE_HS_ENOTSYNCED: error_str = "NimBLE not synced"; break;
      case BLE_HS_EBUSY: error_str = "Busy"; break;
      case BLE_HS_EDONE: error_str = "Already connected"; break;
    }
    ESP_LOGE(TAG, "ble_gap_connect failed: rc=%d (%s), scan_active=%d state=%s", rc, error_str,
             (int) this->scan_active, bridge_state_to_str(this->state));
    this->set_state(BridgeState::ERROR);
    this->start_scan();
  }
}

void ConnectionManager::request_connection(ShellyBluDevice *device) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::request_connection");

  // Already connected/connecting to this device — it can send immediately via loop()
  if (this->active_device == device &&
      (this->state == BridgeState::CONNECTED || this->state == BridgeState::CONNECTING ||
       this->state == BridgeState::ENCRYPTING || this->state == BridgeState::DISCOVERING ||
       this->state == BridgeState::SUBSCRIBING)) {
    ESP_LOGD(TAG, "state: connect_request_ignored already=%s", bridge_state_to_str(this->state));
    return;
  }
  if (device->connects_when_heard()) {
    ESP_LOGD(TAG, "state: connect_when_heard mac=%s", format_mac(device->get_mac()).c_str());
    return;
  }
  this->enqueue_(device);
}

void ConnectionManager::on_device_heard(ShellyBluDevice *device) {
  if (this->state != BridgeState::IDLE && this->state != BridgeState::SCANNING)
    return;
  if (!device->needs_connection())
    return;
  ESP_LOGD(TAG, "state: device_needs_connection=true connecting=true");
  this->enqueue_(device);
}

bool ConnectionManager::on_connect_timeout() {
  if (this->active_device == nullptr || !this->active_device->connects_when_heard())
    return false;
  const uint32_t retry_ms = this->active_device->connect_retry_ms();
  if (!this->retrying_ && retry_ms > 0 && this->queue_empty()) {
    ESP_LOGD(TAG, "state: connect attempt missed the device, trying on for %u ms", (unsigned) retry_ms);
    this->retrying_ = true;
    this->state_entered_at = millis();  // the state stays CONNECTING, its timeout starts again
    this->connect_(this->active_device, static_cast<int32_t>(retry_ms));
    return true;
  }
  ESP_LOGD(TAG, "state: connect attempt missed the device, waiting for its next advertisement");
  this->active_device = nullptr;
  this->connect_next();
  return true;
}

void ConnectionManager::enqueue_(ShellyBluDevice *device) {
  const uint32_t request_start = millis();
  // Already in queue? Check and add under one lock.
  bool already_queued = false;
  {
    LockGuard guard(this->mutex_);
    for (auto *d : this->queue_) {
      if (d == device) {
        already_queued = true;
        break;
      }
    }
    if (!already_queued)
      this->queue_.push_back(device);
  }
  if (already_queued) {
    ESP_LOGD(TAG, "Device already in queue (state=%s)", bridge_state_to_str(this->state));
    // Queue entry exists but bridge is currently idle/scanning: kick queue processing.
    if (this->state == BridgeState::IDLE || this->state == BridgeState::SCANNING) {
      ESP_LOGI(TAG, "Queue contains pending device while idle/scanning, connecting now");
      this->connect_next();
    }
    return;
  }

  const uint8_t *m = device->get_mac();
  ESP_LOGD(TAG, "timing: request_connection ms=%u mac=%s", (unsigned) request_start, format_mac(m).c_str());

  // Start immediately if idle
  if (this->state == BridgeState::IDLE || this->state == BridgeState::SCANNING)
    this->connect_next();
}

void ConnectionManager::connect_next() {
  // A link is still up: its device stays the active one and the queue waits for the disconnect.
  if (this->conn_handle != 0xFFFF)
    return;
  ShellyBluDevice *next = nullptr;
  {
    LockGuard guard(this->mutex_);
    if (!this->queue_.empty()) {
      next = this->queue_.front();
      this->queue_.pop_front();
    }
  }
  if (next == nullptr) {
    this->set_state(BridgeState::IDLE);
    this->start_scan();
    return;
  }
  this->active_device = next;
  this->retrying_ = false;
  this->connect_(next, next->connects_when_heard() ? CONNECT_ATTEMPT_HEARD_MS : CONNECT_ATTEMPT_MS);
}

void ConnectionManager::drop_queued(ShellyBluDevice *device) {
  LockGuard guard(this->mutex_);
  for (auto it = this->queue_.begin(); it != this->queue_.end(); ++it) {
    if (*it == device) {
      this->queue_.erase(it);
      break;
    }
  }
}

// ==================== State Machine ====================

void ConnectionManager::set_state(BridgeState new_state) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::set_state_");
  if (this->state != new_state) {
    ESP_LOGD(TAG, "state: transition %s -> %s", bridge_state_to_str(this->state), bridge_state_to_str(new_state));
    this->state = new_state;
    this->state_entered_at = millis();
    if (new_state == BridgeState::CONNECTED)
      this->last_activity = millis();
  }
}

void ConnectionManager::disconnect() {
  uint16_t handle;
  {
    LockGuard guard(this->link_mutex_);
    handle = this->conn_handle;
    if (handle == 0xFFFF)
      return;
    this->set_state(BridgeState::DISCONNECTING);
  }
  ESP_LOGD(TAG, "Disconnecting...");
  // Outside the lock: NimBLE takes its own. BLE_HS_EALREADY and BLE_HS_ENOTCONN are fine, the event is on its way;
  // after any other error the link is still up, and check_health() asks again.
  const int rc = ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
  if (rc != 0 && rc != BLE_HS_EALREADY && rc != BLE_HS_ENOTCONN)
    ESP_LOGW(TAG, "Disconnect request failed: rc=%d", rc);
}

void ConnectionManager::on_link_down() {
  LockGuard guard(this->link_mutex_);
  this->conn_handle = 0xFFFF;
}

// ==================== Bonds ====================

void ConnectionManager::delete_bond(const uint8_t *mac) {
  ble_addr_t addr;
  addr.type = BLE_ADDR_PUBLIC;
  memcpy(addr.val, mac, 6);
  int rc = ble_store_util_delete_peer(&addr);
  if (rc == 0)
    ESP_LOGI(TAG, "Bond deleted");
  else
    ESP_LOGD(TAG, "No bond to delete (rc=%d)", rc);
}

bool ConnectionManager::check_bond_exists(const uint8_t *mac) {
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

void ConnectionManager::log_all_bonds() {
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

  ESP_LOGI(TAG, "announce: bond_list: total=%d capacity=%d", num_peers, max_bonds);

  if (num_peers == 0) {
    ESP_LOGW(TAG, "announce: bond_list: empty");
    ESP_LOGW(TAG, "announce: action_required: run_provisioning_for_devices");
  } else {
    for (int i = 0; i < num_peers; i++) {
      ESP_LOGI(TAG, "bond_list: entry index=%d mac=%s type=%d", i + 1, format_mac(peer_id_addrs[i].val).c_str(),
               peer_id_addrs[i].type);
    }
  }
}

// ==================== Timeouts ====================

void ConnectionManager::check_idle_timeout() {
  if (this->state != BridgeState::CONNECTED)
    return;
  if (this->host_.conn_has_pending_rpc())
    return;
  if (this->active_device && this->active_device->needs_connection())
    return;
  if (millis() - this->last_activity > IDLE_DISCONNECT_MS) {
    ESP_LOGD(TAG, "Idle timeout, disconnecting");
    this->disconnect();
  }
}

// The states ENCRYPTING to DISCONNECTING need a link. Without one no event will ever move them on, and nothing else
// connects or scans meanwhile: go back to work. Not at once, because the disconnect handler (NimBLE task) clears the
// handle first and sets the next state last.
void ConnectionManager::check_missing_link_(uint32_t now) {
  const bool needs_link = this->state == BridgeState::ENCRYPTING || this->state == BridgeState::DISCOVERING ||
                          this->state == BridgeState::SUBSCRIBING || this->state == BridgeState::CONNECTED ||
                          this->state == BridgeState::DISCONNECTING;
  if (!needs_link || this->conn_handle != 0xFFFF) {
    this->link_missing_ = false;
    return;
  }
  if (!this->link_missing_) {
    this->link_missing_ = true;
    this->link_missing_since_ = now;
    return;
  }
  if (now - this->link_missing_since_ < LINK_MISSING_GRACE_MS)
    return;
  this->link_missing_ = false;
  ESP_LOGW(TAG, "state: %s without a connection, starting over", bridge_state_to_str(this->state));
  this->connect_next();  // the next queued device, or idle and scanning
}

// Connect, disconnect and error-state timeouts.
void ConnectionManager::check_health(uint32_t now) {
  this->check_missing_link_(now);

  // Signed: the NimBLE task may have entered the state after `now` was taken.
  const auto in_state_longer_than = [this, now](uint32_t ms) {
    return (int32_t) (now - this->state_entered_at) > (int32_t) ms;
  };

  // The scan can end without us asking: deleting a bond takes the controller's resolving list through a change that
  // pre-empts a running scan (NimBLE reports it as "scan complete"), and nothing started it again when no
  // connection followed. A run that waits for a device to show up (the Door/Window's pairing mode) then heard
  // nothing at all. While nothing else uses the radio, keep the scan running.
  if ((this->state == BridgeState::IDLE || this->state == BridgeState::SCANNING) && !this->scan_active &&
      this->conn_handle == 0xFFFF && now - this->last_scan_check_ >= 1000) {
    this->last_scan_check_ = now;
    ESP_LOGI(TAG, "scan: not running while idle, starting it again");
    this->start_scan();
  }

  // Listen to the other devices while a connection is open. Only in CONNECTED: connecting, encrypting and
  // discovering have the radio to themselves. NimBLE cannot scan during a connection attempt at all.
  if (this->state == BridgeState::CONNECTED && !this->scan_active && this->conn_handle != 0xFFFF &&
      in_state_longer_than(SCAN_RESUME_DELAY_MS) && now - this->last_scan_check_ >= 1000) {
    this->last_scan_check_ = now;
    this->start_scan();
  }

  // Connect timeout
  if ((this->state == BridgeState::CONNECTING || this->state == BridgeState::ENCRYPTING ||
       this->state == BridgeState::DISCOVERING || this->state == BridgeState::SUBSCRIBING) &&
      in_state_longer_than(CONNECT_TIMEOUT_MS)) {
    ESP_LOGW(TAG, "state: timeout state=%s disconnecting=true", bridge_state_to_str(this->state));
    if (this->state == BridgeState::CONNECTING && this->conn_handle == 0xFFFF) {
      // No link to drop yet: end the attempt. The error recovery below then goes on with the queue.
      ble_gap_conn_cancel();
      this->set_state(BridgeState::ERROR);
    } else {
      this->disconnect();
    }
  }

  // Disconnect timeout: the request failed, or its event never came.
  if (this->state == BridgeState::DISCONNECTING && this->conn_handle != 0xFFFF &&
      in_state_longer_than(DISCONNECT_TIMEOUT_MS)) {
    const int rc = ble_gap_terminate(this->conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    ESP_LOGW(TAG, "state: no disconnect after %u s, asked again rc=%d", (unsigned) (DISCONNECT_TIMEOUT_MS / 1000), rc);
    this->state_entered_at = now;
    if (rc == BLE_HS_ENOTCONN)
      this->host_.conn_link_gone();
  }

  // Error recovery
  if (this->state == BridgeState::ERROR && in_state_longer_than(5000)) {
    if (this->conn_handle != 0xFFFF) {
      ESP_LOGW(TAG, "Error recovery: disconnecting stale connection (handle=%d)", this->conn_handle);
      this->disconnect();
    } else {
      this->set_state(BridgeState::IDLE);
      this->start_scan();
      if (!this->queue_empty()) {
        ESP_LOGI(TAG, "Error recovery: processing queued connection request(s)");
        this->connect_next();
      }
    }
  }
}

}  // namespace esphome::shelly_blu_bridge
