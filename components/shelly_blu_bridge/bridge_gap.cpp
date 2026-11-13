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

// GAP event handler: scan results, connection, encryption, notifications.

// ==================== GAP Event Handler ====================

int ShellyBluBridge::on_gap_event(struct ble_gap_event *event) {
  switch (event->type) {

    // --- Scan Result ---
    case BLE_GAP_EVENT_DISC: {
      auto &desc = event->disc;

      // Find matching device
      ShellyBluDevice *found = nullptr;
      for (auto *d : this->devices_) {
        if (d->matches_mac(desc.addr.val)) { found = d; break; }
      }
      if (!found && this->rpc_waiting_adv_ && this->rpc_target_.matches_mac(desc.addr.val)) {
        this->rpc_waiting_adv_ = false;
        this->rpc_target_.set_addr_type(desc.addr.type);
        this->rpc_target_.set_last_adv_seen_ms(millis());
        ESP_LOGI(TAG, "rpc: target seen rssi=%d addr_type=%u event_type=%u, connecting", desc.rssi,
                 (unsigned) desc.addr.type, (unsigned) desc.event_type);
        this->request_connection(&this->rpc_target_);
        return 0;
      }
      if (!found && this->rpc_waiting_adv_) {
        // Not the target: say which Shelly devices the scan does hear, once each, so a wrong
        // or differently-addressed MAC shows up in the log.
        struct ble_hs_adv_fields seen_fields;
        ShellyMfgInfo seen_info;
        if (ble_hs_adv_parse_fields(&seen_fields, desc.data, desc.length_data) == 0 &&
            shelly_mfg_parse(seen_fields.mfg_data, seen_fields.mfg_data_len, &seen_info)) {
          bool known = false;
          for (uint8_t i = 0; i < this->rpc_seen_count_; i++) {
            if (memcmp(this->rpc_seen_[i], desc.addr.val, 6) == 0) { known = true; break; }
          }
          if (!known && this->rpc_seen_count_ < RPC_SEEN_MAX) {
            memcpy(this->rpc_seen_[this->rpc_seen_count_++], desc.addr.val, 6);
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
        if (pairing_window_open_) {
          struct ble_hs_adv_fields unknown_fields;
          ShellyMfgInfo info;
          if (ble_hs_adv_parse_fields(&unknown_fields, desc.data, desc.length_data) == 0 &&
              shelly_mfg_parse(unknown_fields.mfg_data, unknown_fields.mfg_data_len, &info) &&
              info.has_flags && (info.flags & SHELLY_ADV_FLAG_PAIRING_MODE) != 0) {
            this->report_unknown_device_(desc.addr.val, info.has_model ? info.model_id : 0);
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
        if (fields.svc_data_uuid16 != nullptr && fields.svc_data_uuid16_len > 2) {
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
          if (pairing_window_open_ && (info.flags & SHELLY_ADV_FLAG_PAIRING_MODE) != 0)
            this->claim_pairing_window_(found, info.model_id);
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

    // --- Scan Complete ---
    case BLE_GAP_EVENT_DISC_COMPLETE: {
      ESP_LOGD(TAG, "Scan complete (reason=%d)", event->disc_complete.reason);
      this->scan_active_ = false;
      return 0;
    }

    // --- Connection Established ---
    case BLE_GAP_EVENT_CONNECT: {
      uint32_t connect_event_time = millis();
      ESP_LOGD(TAG, "timing: gap_connect_event ms=%u status=%d",
               (unsigned) connect_event_time, event->connect.status);
      
      if (event->connect.status == 0) {
        this->conn_handle_ = event->connect.conn_handle;
        ESP_LOGI(TAG, "announce: connect: success");
        
        // Check connection security state
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(this->conn_handle_, &desc) == 0) {
          if (this->active_device_ == &this->rpc_target_)
            ESP_LOGI(TAG, "rpc: connected own_addr_type=%u own_addr=%s itvl=%u", (unsigned) desc.our_ota_addr.type,
                     format_mac(desc.our_ota_addr.val).c_str(), (unsigned) desc.conn_itvl);
          ESP_LOGD(TAG, "state: security encrypted=%d authenticated=%d bonded=%d",
                   desc.sec_state.encrypted, desc.sec_state.authenticated, desc.sec_state.bonded);
        }
        
        // Check bond storage status
        if (this->active_device_) {
          bool has_bond = this->check_bond_exists(this->active_device_->get_mac());
          ESP_LOGD(TAG, "state: bond_storage_after_connect=%s", has_bond ? "bonded" : "not_bonded");
        }

        // Skip encryption if device says it doesn't need it (e.g. button READ_KEY phase)
        if (this->active_device_ && !this->active_device_->needs_encryption()) {
          ESP_LOGD(TAG, "state: encryption skipped=true conn_handle=%d", this->conn_handle_);
          if (this->active_device_->needs_rpc_channel()) {
            // Unencrypted RPC (generic rpc_call): the channel still has to be discovered.
            // The official app asks for the longest data length right after connecting.
            int dl = ble_gap_set_data_len(this->conn_handle_, 251, 2120);
            ESP_LOGD(TAG, "rpc: set_data_len rc=%d", dl);
            // Let the device go first, as it does with the phone: there it asks for the MTU
            // about 25 ms after connecting and is only usable once that is answered. Look at
            // the MTU from the ESPHome thread after a pause (log lines from this task get lost).
            this->set_state_(BridgeState::DISCOVERING);
            this->set_timeout("rpc_mtu_check", 600, [this]() {
              if (this->conn_handle_ == 0xFFFF)
                return;
              const uint16_t mtu = ble_att_mtu(this->conn_handle_);
              ESP_LOGI(TAG, "rpc: mtu after 600 ms = %u (%s)", (unsigned) mtu,
                       mtu > 23 ? "device asked for it" : "device did not ask");
              if (mtu > 23)
                this->nimble_discover_services_();
              else
                this->nimble_exchange_mtu_();
            });
            return 0;
          }
          this->set_state_(BridgeState::CONNECTED);
          this->active_device_->on_connected();
          return 0;
        }

        ESP_LOGD(TAG, "state: encryption_init_start conn_handle=%d", this->conn_handle_);
        this->set_state_(BridgeState::ENCRYPTING);
        int rc = ble_gap_security_initiate(this->conn_handle_);
        if (rc == 0) {
          ESP_LOGD(TAG, "state: encryption_waiting_event=true");
        } else if (rc == 2) {  // BLE_HS_EALREADY
          struct ble_gap_conn_desc desc;
          if (ble_gap_conn_find(this->conn_handle_, &desc) == 0 && desc.sec_state.encrypted) {
            ESP_LOGD(TAG, "state: encryption_already_on=true reuse_bond=true");
            vTaskDelay(pdMS_TO_TICKS(200));
            this->nimble_exchange_mtu_();
          } else {
            ESP_LOGD(TAG, "state: encryption_in_progress=true rc=2");
            // Add 10-second timeout for encryption
            this->set_timeout("encryption_timeout", 10000, [this]() {
              ESP_LOGE(TAG, "announce: connect: failed reason=encryption_timeout_s=10");
              this->set_state_(BridgeState::ERROR);
              ble_gap_terminate(this->conn_handle_, BLE_ERR_REM_USER_CONN_TERM);
            });
          }
        } else {
          ESP_LOGE(TAG, "ble_gap_security_initiate failed: %d", rc);
          this->set_state_(BridgeState::ERROR);
          ble_gap_terminate(this->conn_handle_, BLE_ERR_REM_USER_CONN_TERM);
        }
      } else {
        ESP_LOGW(TAG, "Connect failed (status=%d)", event->connect.status);
        if (this->active_device_) {
          const uint8_t *m = this->active_device_->get_mac();
          ESP_LOGW(TAG, "Connect fail target MAC: %s", format_mac(m).c_str());
        }
        this->conn_handle_ = 0xFFFF;
        this->set_state_(BridgeState::ERROR);
        this->nimble_start_scan_();
        if (this->rpc_job_active_ && this->active_device_ == &this->rpc_target_)
          this->finish_rpc_job_(this->rpc_job_seq_, false, "connect failed");
      }
      return 0;
    }

    // --- Disconnection ---
    case BLE_GAP_EVENT_DISCONNECT: {
      uint32_t disconnect_time = millis();
      uint8_t disconnect_reason = event->disconnect.reason;
      ESP_LOGD(TAG, "timing: disconnect_event ms=%u reason=%d",
               (unsigned) disconnect_time, disconnect_reason);
      ESP_LOGI(TAG, "announce: disconnect: reason=%d", disconnect_reason);

      bool expected_disconnect = false;
      if (disconnect_reason == 0x13 && this->active_device_ != nullptr) {
        expected_disconnect = this->active_device_->on_status_19_disconnect();
      }
      this->conn_handle_ = 0xFFFF;
      this->gatt_disc_pending_ = false;  // the discovery died with the link
      this->pending_read_uuid_.active = false;
      this->pending_read_uuid_.cb = nullptr;
      this->pending_gatt_op_.active = false;
      this->pending_gatt_op_.disc_found = false;
      this->pending_gatt_op_.disc_in_progress = false;
      this->rx_poll_in_flight_ = false;
      this->rpc_read_in_flight_ = false;

      // Cancel any active polling
      this->cancel_interval("passive_encryption_poll");

      // Fail all pending RPCs
      for (auto &rpc : this->pending_rpcs_) {
        if (rpc.callback) rpc.callback(false, "");
      }
      this->pending_rpcs_.clear();

      // Delete bond if requested (e.g. after start_pairing() while connected)
      if (this->pending_delete_bond_ && this->active_device_) {
        this->pending_delete_bond_ = false;
        this->delete_bond(this->active_device_->get_mac());
      }

      // Notify active device
      if (this->active_device_) {
        this->active_device_->on_disconnected();
        this->active_device_ = nullptr;
      }

      if (!expected_disconnect && this->state_ != BridgeState::DISCONNECTING) {
        this->set_state_(BridgeState::ERROR);
        this->nimble_start_scan_();
      } else {
        // Clean disconnect — connect next queued device or go idle
        this->connect_next_in_queue_();
      }
      return 0;
    }

    // --- Encryption Changed ---
    case BLE_GAP_EVENT_ENC_CHANGE: {
      // Cancel encryption timeout
      this->cancel_timeout("encryption_timeout");
      
      if (event->enc_change.status == 0) {
        // Check actual encryption state (status==0 just means "change succeeded", not "encrypted")
        struct ble_gap_conn_desc desc;
        bool encrypted = (ble_gap_conn_find(this->conn_handle_, &desc) == 0) && desc.sec_state.encrypted;
        
         ESP_LOGD(TAG, "state: enc_change encrypted=%s authenticated=%s bonded=%s",
                 encrypted ? "YES" : "NO",
                 desc.sec_state.authenticated ? "YES" : "no",
                 desc.sec_state.bonded ? "yes" : "no");
        
        // Only proceed if encryption is actually ON
        if (encrypted) {
           ESP_LOGI(TAG, "announce: connect: encryption_established");
          
          // Active encryption (state = ENCRYPTING) - used by TRV
          if (this->state_ == BridgeState::ENCRYPTING) {
            vTaskDelay(pdMS_TO_TICKS(200));
            this->nimble_exchange_mtu_();
          } else {
            ESP_LOGD(TAG, "Encryption detected in state=%s (no action needed)", 
                     bridge_state_to_str(this->state_));
          }
        } else {
          // Encryption starting but not complete yet
          ESP_LOGD(TAG, "state: enc_change encryption_starting=true");
        }
      } else {
        // Only treat encryption failure as error if we were actually trying to encrypt
        if (this->state_ == BridgeState::ENCRYPTING) {
          ESP_LOGW(TAG, "Encryption failed (status=%u)", (unsigned) event->enc_change.status);
          this->set_state_(BridgeState::ERROR);
          ble_gap_terminate(this->conn_handle_, BLE_ERR_REM_USER_CONN_TERM);
        } else {
          // We skipped encryption intentionally, ignore peripheral-initiated encryption attempts
          ESP_LOGD(TAG, "Encryption failed (status=%u), but encryption was skipped - ignoring", 
                   (unsigned) event->enc_change.status);
        }
      }
      return 0;
    }

    // --- Notification Received ---
    case BLE_GAP_EVENT_NOTIFY_RX: {
      uint16_t handle = event->notify_rx.attr_handle;
      struct os_mbuf *om = event->notify_rx.om;
      uint16_t len = OS_MBUF_PKTLEN(om);
      std::string data(len, '\0');
      os_mbuf_copydata(om, 0, len, &data[0]);
      ESP_LOGD(TAG, "Notification on handle %d (%d bytes)", handle, len);
      this->queue_notify_(handle, data);
      return 0;
    }

    // --- Repeat Pairing ---
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
      // If device doesn't need encryption (e.g. multiclick config), ignore the repeat pairing request
      if (this->active_device_ && !this->active_device_->needs_encryption()) {
          ESP_LOGD(TAG, "state: repeat_pairing ignored encryption_not_needed=true");
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
      }
      
      // Otherwise, delete old bond and retry pairing (normal provisioning flow)
      struct ble_gap_conn_desc desc;
      ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc);
      ble_store_util_delete_peer(&desc.peer_id_addr);
      ESP_LOGI(TAG, "Re-pairing: deleted old bond, retrying");
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    // --- MTU Exchange ---
    case BLE_GAP_EVENT_MTU: {
      this->negotiated_mtu_ = event->mtu.value;
      ESP_LOGI(TAG, "MTU updated: %d", event->mtu.value);
      return 0;
    }

    // --- Passkey Entry (MITM pairing) ---
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
      struct ble_sm_io pkey = {};
      ESP_LOGD(TAG, "ble: passkey_action type=%d", event->passkey.params.action);
      switch (event->passkey.params.action) {
        case BLE_SM_IOACT_INPUT: {
          SHELLY_BLU_THREAD_CHECK("device get_ble_passkey() asked from the SMP callback");
          uint32_t passkey = this->active_device_ ? this->active_device_->get_ble_passkey() : 0;
          pkey.action  = BLE_SM_IOACT_INPUT;
          pkey.passkey = passkey;
          // The peer asked for Passkey Entry, so the value actually matters here — name
          // where it came from, because a wrong one fails the bond with nothing else to
          // go on.
          ESP_LOGI(TAG, "announce: pairing: passkey_entry inject=%06u source=%s",
                   (unsigned) passkey,
                   this->active_device_ ? this->active_device_->ble_passkey_source() : "none");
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

    default: {
      if (this->conn_handle_ != 0xFFFF) {
        struct ble_gap_conn_desc desc;
        bool enc = (ble_gap_conn_find(this->conn_handle_, &desc) == 0) && desc.sec_state.encrypted;
        
        // Better event identification
        const char* event_name = "UNKNOWN";
        if (event->type == 38) event_name = "EVENT_38";
        
        ESP_LOGD(TAG, "GAP event type=%d (%s), state=%s, encrypted=%s, bonded=%s",
                 event->type, event_name,
                 bridge_state_to_str(this->state_),
                 enc ? "yes" : "no",
                 desc.sec_state.bonded ? "yes" : "no");
        
        // Handle encryption completion for active encryption (TRV)
        if (enc && this->state_ == BridgeState::ENCRYPTING) {
          ESP_LOGD(TAG, "state: encryption_detected event=%d proceeding=true", event->type);
          this->cancel_timeout("encryption_timeout");
          this->nimble_exchange_mtu_();
        }
      } else {
        ESP_LOGV(TAG, "GAP event type=%d", event->type);
      }
      return 0;
    }
  }

  return 0;
}

}  // namespace esphome::shelly_blu_bridge
