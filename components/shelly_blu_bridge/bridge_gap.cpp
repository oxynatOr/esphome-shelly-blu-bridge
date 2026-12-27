#include "shelly_blu_bridge.h"
#include "shelly_mfg.h"
#include "const.h"
#include "common_format.h"
#include "esphome/core/application.h"
#ifdef SHELLY_BLU_THREAD_CHECKS
#include "esp_timer.h"
#endif
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include "nimble_includes.h"

#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// GAP event handler: scan results, connection, encryption, notifications.

// ==================== GAP Event Handler ====================

int ShellyBluBridge::on_gap_event(struct ble_gap_event *event) {
  switch (event->type) {
    case BLE_GAP_EVENT_DISC:
      return this->on_gap_disc_(event);
    case BLE_GAP_EVENT_DISC_COMPLETE:
      return this->on_gap_disc_complete_(event);
    case BLE_GAP_EVENT_CONNECT:
      return this->on_gap_connect_(event);
    case BLE_GAP_EVENT_DISCONNECT:
      return this->on_gap_disconnect_(event);
    case BLE_GAP_EVENT_ENC_CHANGE:
      return this->on_gap_enc_change_(event);
    case BLE_GAP_EVENT_NOTIFY_RX:
      return this->on_gap_notify_rx_(event);
    case BLE_GAP_EVENT_REPEAT_PAIRING:
      return this->on_gap_repeat_pairing_(event);
    case BLE_GAP_EVENT_MTU:
      return this->on_gap_mtu_(event);
    case BLE_GAP_EVENT_PASSKEY_ACTION:
      return this->on_gap_passkey_action_(event);
    default:
      return this->on_gap_other_(event);
  }
}

// Scan Result
// One advertisement for the running "scan for Shelly devices". The address is stored big endian, as it is written.
void ShellyBluBridge::feed_scan_report_(const struct ble_gap_disc_desc &desc) {
  struct ble_hs_adv_fields fields;
  if (ble_hs_adv_parse_fields(&fields, desc.data, desc.length_data) != 0)
    return;
  ShellyMfgInfo info;
  const bool mfg = is_shelly_mfg_data(fields.mfg_data, fields.mfg_data_len);
  if (mfg)
    shelly_mfg_parse(fields.mfg_data, fields.mfg_data_len, &info);
  uint8_t mac[6];
  for (int i = 0; i < 6; i++)
    mac[i] = desc.addr.val[5 - i];
  const char *name = reinterpret_cast<const char *>(fields.name);
  LockGuard guard(this->scan_mutex_);
  this->scan_report_.feed(mac, desc.rssi, mfg, info.has_model, info.model_id, info.has_flags, info.flags, name,
                          fields.name_len);
}

int ShellyBluBridge::on_gap_disc_(struct ble_gap_event *event) {
  auto &desc = event->disc;
  if (this->scan_report_active_.load(std::memory_order_relaxed))
    this->feed_scan_report_(desc);

  // Find matching device
  ShellyBluDevice *found = nullptr;
  for (auto *d : this->devices_) {
    if (d->matches_mac(desc.addr.val)) { found = d; break; }
  }
  // Not while connected: the target would be queued and connected to later, when it may no longer be advertising.
  const bool rpc_looking = rpc_.waiting_for_target() && !conn_.is_connected_to_device();
  if (!found && rpc_looking && rpc_.target().matches_mac(desc.addr.val)) {
    ESP_LOGI(TAG, "rpc: target seen rssi=%d addr_type=%u event_type=%u, connecting", desc.rssi,
             (unsigned) desc.addr.type, (unsigned) desc.event_type);
    rpc_.target_seen(desc.addr.type, millis());
    return 0;
  }
  if (!found && rpc_looking) {
    // Not the target: say which Shelly devices the scan does hear, once each, so a wrong
    // or differently-addressed MAC shows up in the log.
    struct ble_hs_adv_fields seen_fields;
    ShellyMfgInfo seen_info;
    if (ble_hs_adv_parse_fields(&seen_fields, desc.data, desc.length_data) == 0 &&
        shelly_mfg_parse(seen_fields.mfg_data, seen_fields.mfg_data_len, &seen_info)) {
      if (rpc_.note_other_device(desc.addr.val)) {
        uint8_t addr[6];
        memcpy(addr, desc.addr.val, 6);
        const int rssi = desc.rssi;
        const uint16_t model = seen_info.has_model ? seen_info.model_id : 0;
        const unsigned flags = seen_info.has_flags ? seen_info.flags : 0;
        this->defer([addr, rssi, model, flags]() {
          ESP_LOGI(TAG, "rpc: scan hears shelly device mac=%s rssi=%d model=0x%04X flags=0x%04X",
                   format_mac(addr).c_str(), rssi, (unsigned) model, flags);
        });
      }
    }
  }
  if (!found) {
    // Unconfigured device. Normally nothing to do, and the early return keeps the scan
    // path cheap; while the global pair button is waiting we do look, so a device the
    // user has not declared yet can at least be named.
    if (pairing_.window_open()) {
      struct ble_hs_adv_fields unknown_fields;
      ShellyMfgInfo info;
      if (ble_hs_adv_parse_fields(&unknown_fields, desc.data, desc.length_data) == 0 &&
          shelly_mfg_parse(unknown_fields.mfg_data, unknown_fields.mfg_data_len, &info) &&
          info.has_flags && (info.flags & SHELLY_ADV_FLAG_PAIRING_MODE) != 0) {
        pairing_.report_unknown_device(desc.addr.val, info.has_model ? info.model_id : 0);
      }
    }
    return 0;
  }
  // Written to the device by loop(), together with everything else it does about this advertisement.
  const uint8_t addr_type = desc.addr.type;
  const uint32_t seen_ms = millis();

  // Debug logging for button advertisements
  uint32_t adv_time = millis();
  ESP_LOGV(TAG, "TIMING: Advertisement from device at %u ms, RSSI=%d, event_type=%d, data_len=%d",
           (unsigned) adv_time, desc.rssi, desc.event_type, desc.length_data);
  
  // Log raw advertisement data (first 20 bytes)
  if (desc.length_data > 0) {
    char hex_str[80] = {0};
    int max_bytes = desc.length_data > 20 ? 20 : desc.length_data;
    for (int i = 0; i < max_bytes; i++) {
      snprintf(hex_str + (i*3), 4, "%02X ", desc.data[i]);
    }
    ESP_LOGV(TAG, "ADV Data: %s%s", hex_str, desc.length_data > 20 ? "..." : "");
  }
  
  ESP_LOGV(TAG, "Device found in scan (RSSI=%d, type=%d)", desc.rssi, desc.event_type);

  // Parse BTHome advertisement
  BtHomeData parsed;
  bool has_flags = false;
  uint16_t flags = 0;
  struct ble_hs_adv_fields fields;
  if (ble_hs_adv_parse_fields(&fields, desc.data, desc.length_data) == 0) {
    // Service data of the BTHome UUID 0xFCD2 (little endian on air); anything else is not ours to decode.
    if (fields.svc_data_uuid16 != nullptr && fields.svc_data_uuid16_len > 2 && fields.svc_data_uuid16[0] == 0xD2 &&
        fields.svc_data_uuid16[1] == 0xFC) {
      ESP_LOGV(TAG, "BTHome svc_data len=%d enc_key=%s",
               fields.svc_data_uuid16_len, found->get_encryption_key() ? "yes" : "no");
      parsed = BtHomeParser::parse(fields.svc_data_uuid16 + 2,
                                   fields.svc_data_uuid16_len - 2,
                                   found->get_mac(),
                                   found->get_encryption_key());
    } else if (fields.mfg_data != nullptr && fields.mfg_data_len > 2 &&
               !is_shelly_mfg_data(fields.mfg_data, fields.mfg_data_len)) {
      ESP_LOGV(TAG, "BTHome mfg_data len=%d enc_key=%s",
               fields.mfg_data_len, found->get_encryption_key() ? "yes" : "no");
      parsed = BtHomeParser::parse(fields.mfg_data + 2, fields.mfg_data_len - 2,
                                   found->get_mac(),
                                   found->get_encryption_key());
    }
    // The Allterco block rides in the scan response, next to (not inside) the BTHome
    // service data, and carries the pairing-mode flag plus the model id.
    ShellyMfgInfo info;
    if (fields.mfg_data != nullptr &&
        shelly_mfg_parse(fields.mfg_data, fields.mfg_data_len, &info) && info.has_flags) {
      ESP_LOGV(TAG, "shelly mfg flags=0x%04X pairing_mode=%s model=0x%04X", info.flags,
               (info.flags & SHELLY_ADV_FLAG_PAIRING_MODE) ? "yes" : "no", info.model_id);
      if (pairing_.window_open() && (info.flags & SHELLY_ADV_FLAG_PAIRING_MODE) != 0)
        pairing_.claim(found, info.model_id);
      has_flags = true;
      flags = info.flags;
    }
  }

  // Everything the device does about this advertisement happens in loop(): its pairing-mode flags,
  // its BTHome frame (MIC failures are forwarded too, so a device can surface "wrong bindkey" instead
  // of silently going quiet), and the decision to connect. A bare advertisement, with no frame and no
  // flags, is queued as well because that decision needs it; a run of those from one device collapses
  // into a single entry.
  const bool has_data = parsed.valid || parsed.mic_failed;
  {
    LockGuard guard(this->bthome_mutex_);
    const bool bare = !has_data && !has_flags;
    if (bare && !this->bthome_queue_.empty() && this->bthome_queue_.back().device == found &&
        !this->bthome_queue_.back().has_data && !this->bthome_queue_.back().has_flags) {
      // this device is already waiting for its connect decision
    } else {
      if (this->bthome_queue_.size() >= BTHOME_QUEUE_MAX) {
        this->bthome_queue_.pop_front();
        this->bthome_dropped_++;
      }
      PendingBtHome item{found, parsed};
      item.has_data = has_data;
      item.has_flags = has_flags;
      item.flags = flags;
      item.addr_type = addr_type;
      item.seen_ms = seen_ms;
#ifdef SHELLY_BLU_THREAD_CHECKS
      item.enq_us = (uint32_t) esp_timer_get_time();
#endif
      this->bthome_queue_.push_back(std::move(item));
    }
  }
  App.wake_loop_threadsafe();
  return 0;
}

// Scan Complete
int ShellyBluBridge::on_gap_disc_complete_(struct ble_gap_event *event) {
  ESP_LOGD(TAG, "Scan complete (reason=%d)", event->disc_complete.reason);
  conn_.scan_active = false;
  return 0;
}

// Waits for a device that asks for the MTU itself (Bulb Gen3). Goes on as soon as the exchange is done; after the
// limit it asks for the MTU itself and goes on.
void ShellyBluBridge::rpc_wait_device_mtu_(uint32_t waited_ms) {
  if (conn_.conn_handle == 0xFFFF)
    return;
  const uint16_t mtu = ble_att_mtu(conn_.conn_handle);
  if (mtu > 23) {
    ESP_LOGI(TAG, "rpc: device asked for the MTU after %u ms, mtu=%u", (unsigned) waited_ms, (unsigned) mtu);
    this->nimble_discover_services_();
    return;
  }
  if (waited_ms >= RPC_DEVICE_MTU_WAIT_MS) {
    ESP_LOGI(TAG, "rpc: device did not ask for the MTU within %u ms, asking", (unsigned) waited_ms);
    this->nimble_exchange_mtu_();
    return;
  }
  this->set_timeout("rpc_mtu_check", 100, [this, waited_ms]() { this->rpc_wait_device_mtu_(waited_ms + 100); });
}

// Connection Established
int ShellyBluBridge::on_gap_connect_(struct ble_gap_event *event) {
  uint32_t connect_event_time = millis();
  ESP_LOGD(TAG, "timing: gap_connect_event ms=%u status=%d",
           (unsigned) connect_event_time, event->connect.status);
  
  if (event->connect.status == 0) {
    conn_.conn_handle = event->connect.conn_handle;
    ESP_LOGI(TAG, "announce: connect: success");
    
    // Check connection security state
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(conn_.conn_handle, &desc) == 0) {
      if (rpc_.target_is(conn_.active_device))
        ESP_LOGI(TAG, "rpc: connected own_addr_type=%u own_addr=%s itvl=%u", (unsigned) desc.our_ota_addr.type,
                 format_mac(desc.our_ota_addr.val).c_str(), (unsigned) desc.conn_itvl);
      ESP_LOGD(TAG, "state: security encrypted=%d authenticated=%d bonded=%d",
               desc.sec_state.encrypted, desc.sec_state.authenticated, desc.sec_state.bonded);
    }
    
    // Check bond storage status
    if (conn_.active_device) {
      bool has_bond = conn_.check_bond_exists(conn_.active_device->get_mac());
      ESP_LOGD(TAG, "state: bond_storage_after_connect=%s", has_bond ? "bonded" : "not_bonded");
    }

    // Skip encryption if device says it doesn't need it (e.g. button READ_KEY phase)
    if (conn_.active_device && !conn_.active_device->needs_encryption()) {
      ESP_LOGD(TAG, "state: encryption skipped=true conn_handle=%d", conn_.conn_handle);
      if (conn_.active_device->needs_rpc_channel()) {
        // Unencrypted RPC (generic rpc_call): the channel still has to be discovered.
        // Let the device go first, as it does with the phone: the device asks for the MTU itself and is only usable
        // once that is answered (an HCI log of the bridge showed its request arriving about 0.9 s after the connect,
        // later than with a phone, and our own MTU request sent in the meantime left it unanswered). No data length
        // request of our own either: the phone sends it after the MTU exchange, and the host does one by itself.
        // Look at the MTU from the ESPHome thread after a pause (log lines from this task get lost).
        conn_.set_state(BridgeState::DISCOVERING);
        this->set_timeout("rpc_mtu_check", 100, [this]() { this->rpc_wait_device_mtu_(100); });
        return 0;
      }
      conn_.set_state(BridgeState::CONNECTED);
      conn_.active_device->on_connected();
      return 0;
    }

    ESP_LOGD(TAG, "state: encryption_init_start conn_handle=%d", conn_.conn_handle);
    conn_.set_state(BridgeState::ENCRYPTING);
    int rc = ble_gap_security_initiate(conn_.conn_handle);
    if (rc == 0) {
      ESP_LOGD(TAG, "state: encryption_waiting_event=true");
    } else if (rc == BLE_HS_EALREADY) {
      struct ble_gap_conn_desc desc;
      if (ble_gap_conn_find(conn_.conn_handle, &desc) == 0 && desc.sec_state.encrypted) {
        ESP_LOGD(TAG, "state: encryption_already_on=true reuse_bond=true");
        // A pause before the MTU exchange, but not inside the NimBLE host task: that would stall the whole stack.
        this->set_timeout("mtu_after_enc", 200, [this]() {
          if (conn_.conn_handle != 0xFFFF && conn_.state == BridgeState::ENCRYPTING)
            this->nimble_exchange_mtu_();
        });
      } else {
        ESP_LOGD(TAG, "state: encryption_in_progress=true rc=2");
        // Add 10-second timeout for encryption
        this->set_timeout("encryption_timeout", 10000, [this]() {
          ESP_LOGE(TAG, "announce: connect: failed reason=encryption_timeout_s=10");
          conn_.set_state(BridgeState::ERROR);
          ble_gap_terminate(conn_.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        });
      }
    } else {
      ESP_LOGE(TAG, "ble_gap_security_initiate failed: %d", rc);
      conn_.set_state(BridgeState::ERROR);
      ble_gap_terminate(conn_.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
  } else if (event->connect.status == BLE_HS_ETIMEOUT && conn_.on_connect_timeout()) {
    // It goes on with the next advertisement.
  } else {
    ESP_LOGW(TAG, "Connect failed (status=%d)", event->connect.status);
    if (conn_.active_device) {
      const uint8_t *m = conn_.active_device->get_mac();
      ESP_LOGW(TAG, "Connect fail target MAC: %s", format_mac(m).c_str());
    }
    conn_.conn_handle = 0xFFFF;
    conn_.set_state(BridgeState::ERROR);
    conn_.start_scan();
    if (rpc_.target_is(conn_.active_device))
      rpc_.on_connect_failed();
    else if (conn_.active_device != nullptr)
      conn_.active_device->on_connect_failed();
  }
  return 0;
}

// Disconnection
int ShellyBluBridge::on_gap_disconnect_(struct ble_gap_event *event) {
  uint32_t disconnect_time = millis();
  uint8_t disconnect_reason = event->disconnect.reason;
  ESP_LOGD(TAG, "timing: disconnect_event ms=%u reason=%d",
           (unsigned) disconnect_time, disconnect_reason);
  ESP_LOGI(TAG, "announce: disconnect: reason=%d", disconnect_reason);

  bool expected_disconnect = false;
  if (disconnect_reason == 0x13 && conn_.active_device != nullptr) {
    expected_disconnect = conn_.active_device->on_status_19_disconnect();
  }
  conn_.on_link_down();
  // Timers of this connection must not act on the next one.
  this->cancel_timeout("encryption_timeout");
  this->cancel_timeout("mtu_after_enc");
  this->cancel_timeout("cccd_settle");
  gatt_.on_link_down();
  rpc_.on_disconnect();

  // Delete bond if requested (e.g. after start_pairing() while connected)
  if (conn_.pending_delete_bond && conn_.active_device) {
    conn_.pending_delete_bond = false;
    this->delete_bond(conn_.active_device->get_mac());
  }

  // Notify active device
  if (conn_.active_device) {
    conn_.active_device->on_disconnected();
    conn_.active_device = nullptr;
  }

  if (!expected_disconnect && conn_.state != BridgeState::DISCONNECTING) {
    conn_.set_state(BridgeState::ERROR);
    conn_.start_scan();
  } else {
    // Clean disconnect — connect next queued device or go idle
    conn_.connect_next();
  }
  return 0;
}

// The event above, for a link NimBLE has dropped without reporting it (see ConnectionManager::check_health()).
void ShellyBluBridge::conn_link_gone() {
  struct ble_gap_event event = {};
  event.type = BLE_GAP_EVENT_DISCONNECT;
  event.disconnect.reason = BLE_HS_ENOTCONN;
  this->on_gap_disconnect_(&event);
}

// Encryption Changed
int ShellyBluBridge::on_gap_enc_change_(struct ble_gap_event *event) {
  // Cancel encryption timeout
  this->cancel_timeout("encryption_timeout");
  
  if (event->enc_change.status == 0) {
    // Check actual encryption state (status==0 just means "change succeeded", not "encrypted")
    struct ble_gap_conn_desc desc = {};  // stays zero when the connection is not found
    bool encrypted = (ble_gap_conn_find(conn_.conn_handle, &desc) == 0) && desc.sec_state.encrypted;
    
     ESP_LOGD(TAG, "state: enc_change encrypted=%s authenticated=%s bonded=%s",
             encrypted ? "YES" : "NO",
             desc.sec_state.authenticated ? "YES" : "no",
             desc.sec_state.bonded ? "yes" : "no");
    
    // Only proceed if encryption is actually ON
    if (encrypted) {
       ESP_LOGI(TAG, "announce: connect: encryption_established");
      
      // Active encryption (state = ENCRYPTING) - used by TRV
      if (conn_.state == BridgeState::ENCRYPTING) {
        // Pause before the MTU exchange, outside the NimBLE host task (a delay here stalls scan and ACL too).
        this->set_timeout("mtu_after_enc", 200, [this]() {
          if (conn_.conn_handle != 0xFFFF && conn_.state == BridgeState::ENCRYPTING)
            this->nimble_exchange_mtu_();
        });
      } else {
        ESP_LOGD(TAG, "Encryption detected in state=%s (no action needed)", 
                 bridge_state_to_str(conn_.state));
      }
    } else {
      // Encryption starting but not complete yet
      ESP_LOGD(TAG, "state: enc_change encryption_starting=true");
    }
  } else {
    // Only treat encryption failure as error if we were actually trying to encrypt
    if (conn_.state == BridgeState::ENCRYPTING) {
      ESP_LOGW(TAG, "Encryption failed (status=%u)", (unsigned) event->enc_change.status);
      conn_.set_state(BridgeState::ERROR);
      ble_gap_terminate(conn_.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    } else {
      // We skipped encryption intentionally, ignore peripheral-initiated encryption attempts
      ESP_LOGD(TAG, "Encryption failed (status=%u), but encryption was skipped - ignoring", 
               (unsigned) event->enc_change.status);
    }
  }
  return 0;
}

// Notification Received
int ShellyBluBridge::on_gap_notify_rx_(struct ble_gap_event *event) {
  uint16_t handle = event->notify_rx.attr_handle;
  struct os_mbuf *om = event->notify_rx.om;
  uint16_t len = OS_MBUF_PKTLEN(om);
  std::string data(len, '\0');
  os_mbuf_copydata(om, 0, len, &data[0]);
  ESP_LOGD(TAG, "Notification on handle %d (%d bytes)", handle, len);
  this->queue_notify_(handle, data);
  return 0;
}

// Repeat Pairing
int ShellyBluBridge::on_gap_repeat_pairing_(struct ble_gap_event *event) {
  // If device doesn't need encryption (e.g. multiclick config), ignore the repeat pairing request
  if (conn_.active_device && !conn_.active_device->needs_encryption()) {
      ESP_LOGD(TAG, "state: repeat_pairing ignored encryption_not_needed=true");
    return BLE_GAP_REPEAT_PAIRING_IGNORE;
  }
  
  // Otherwise, delete old bond and retry pairing (normal provisioning flow)
  struct ble_gap_conn_desc desc;
  if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) != 0) {
    ESP_LOGW(TAG, "Re-pairing: connection not found, ignoring the request");
    return BLE_GAP_REPEAT_PAIRING_IGNORE;
  }
  ble_store_util_delete_peer(&desc.peer_id_addr);
  ESP_LOGI(TAG, "Re-pairing: deleted old bond, retrying");
  return BLE_GAP_REPEAT_PAIRING_RETRY;
}

// MTU Exchange
int ShellyBluBridge::on_gap_mtu_(struct ble_gap_event *event) {
  conn_.negotiated_mtu = event->mtu.value;
  ESP_LOGI(TAG, "MTU updated: %d", event->mtu.value);
  return 0;
}

// Passkey Entry (MITM pairing)
int ShellyBluBridge::on_gap_passkey_action_(struct ble_gap_event *event) {
  struct ble_sm_io pkey = {};
  ESP_LOGD(TAG, "ble: passkey_action type=%d", event->passkey.params.action);
  switch (event->passkey.params.action) {
    case BLE_SM_IOACT_INPUT: {
      SHELLY_BLU_THREAD_CHECK("device get_ble_passkey() asked from the SMP callback");
      uint32_t passkey = conn_.active_device ? conn_.active_device->get_ble_passkey() : 0;
      pkey.action  = BLE_SM_IOACT_INPUT;
      pkey.passkey = passkey;
      // The peer asked for Passkey Entry, so the value actually matters here — name
      // where it came from, because a wrong one fails the bond with nothing else to
      // go on.
      ESP_LOGI(TAG, "announce: pairing: passkey_entry source=%s",
               conn_.active_device ? conn_.active_device->ble_passkey_source() : "none");
      ESP_LOGV(TAG, "announce: pairing: passkey_entry inject=%06u", (unsigned) passkey);
      break;
    }
    case BLE_SM_IOACT_NUMCMP:
      // Numeric comparison (LE SC) — auto-accept
      pkey.action        = BLE_SM_IOACT_NUMCMP;
      pkey.numcmp_accept = 1;
      ESP_LOGI(TAG, "announce: pairing: numeric_comparison auto_accept=true");
      break;
    default:
      ESP_LOGW(TAG, "Unhandled passkey action %d", event->passkey.params.action);
      return 0;
  }
  ble_sm_inject_io(event->passkey.conn_handle, &pkey);
  return 0;
}

// any other event
int ShellyBluBridge::on_gap_other_(struct ble_gap_event *event) {
  if (conn_.conn_handle != 0xFFFF) {
    struct ble_gap_conn_desc desc = {};  // stays zero when the connection is not found
    bool enc = (ble_gap_conn_find(conn_.conn_handle, &desc) == 0) && desc.sec_state.encrypted;
    
    // Better event identification
    const char* event_name = "UNKNOWN";
    if (event->type == 38) event_name = "EVENT_38";
    
    ESP_LOGD(TAG, "GAP event type=%d (%s), state=%s, encrypted=%s, bonded=%s",
             event->type, event_name,
             bridge_state_to_str(conn_.state),
             enc ? "yes" : "no",
             desc.sec_state.bonded ? "yes" : "no");
    
    // Handle encryption completion for active encryption (TRV)
    if (enc && conn_.state == BridgeState::ENCRYPTING) {
      ESP_LOGD(TAG, "state: encryption_detected event=%d proceeding=true", event->type);
      this->cancel_timeout("encryption_timeout");
      this->nimble_exchange_mtu_();
    }
  } else {
    ESP_LOGV(TAG, "GAP event type=%d", event->type);
  }
  return 0;
}


}  // namespace esphome::shelly_blu_bridge
