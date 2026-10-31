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

static int gap_event_cb(struct ble_gap_event *event, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  return bridge->on_gap_event(event);
}

// ==================== GATT Read Callback ====================

// TRV uses a streaming FIFO: each Read Request returns the next chunk.
// We re-issue reads until accumulated bytes >= expected_response_len_ (signalled via rx_ctl notify).
static int gattc_read_data_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                               struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  // In every exit below the buffer is emptied before the flag goes down: the flag is what lets
  // loop() start the next read, and that read clears and refills the same string.
  if (error->status != 0) {
    ESP_LOGE(TAG, "DATA read failed (status=%d)", error->status);
    bridge->rx_accumulated_.clear();
    bridge->rpc_read_in_flight_ = false;
    return 0;
  }
  if (!attr || !attr->om) {
    ESP_LOGV(TAG, "DATA read: no data in callback");
    bridge->rx_accumulated_.clear();
    bridge->rpc_read_in_flight_ = false;
    return 0;
  }

  uint16_t len = OS_MBUF_PKTLEN(attr->om);
  std::string chunk(len, '\0');
  os_mbuf_copydata(attr->om, 0, len, &chunk[0]);
  bridge->rx_accumulated_ += chunk;

  uint32_t got  = (uint32_t) bridge->rx_accumulated_.size();
  uint32_t want = bridge->expected_response_len_;
  ESP_LOGD(TAG, "RX DATA chunk %u bytes, total %u/%u", len, (unsigned) got, (unsigned) want);

  if (got < want) {
    int rc = ble_gattc_read(conn_handle, bridge->get_handle_data(), gattc_read_data_cb, bridge);
    if (rc != 0) {
      ESP_LOGE(TAG, "DATA re-read failed (%d), dispatching %u/%u bytes", rc, (unsigned) got, (unsigned) want);
      bridge->queue_notify_(bridge->get_handle_data(), bridge->rx_accumulated_);
      bridge->rx_accumulated_.clear();
      bridge->rpc_read_in_flight_ = false;
    }
    return 0;
  }

  ESP_LOGD(TAG, "RX DATA complete (%u bytes): %.200s%s",
           (unsigned) got, bridge->rx_accumulated_.c_str(), got > 200 ? "..." : "");
  bridge->queue_notify_(bridge->get_handle_data(), bridge->rx_accumulated_);
  bridge->rx_accumulated_.clear();
  bridge->rpc_read_in_flight_ = false;
  return 0;
}

// ==================== GATT Write Callbacks ====================

static int gattc_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                           struct ble_gatt_attr *attr, void *arg) {
  if (error->status == 0) {
    ESP_LOGD(TAG, "rpc: data_write_ok frame_sent=true");
    if (arg != nullptr) static_cast<ShellyBluBridge *>(arg)->rpc_tx_done_ = true;
  } else {
    ESP_LOGD(TAG, "DATA write failed (status=%d)", error->status);
  }
  return 0;
}

static int tx_ctl_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                            struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  if (error->status != 0) {
    ESP_LOGW(TAG, "TX_CTL WriteReq failed (status=%d)", error->status);
    bridge->on_tx_ctl_failed_(error->status);
    return 0;
  }
  bridge->tx_ctl_retries_ = 0;
  const std::string &frame = bridge->get_pending_tx_frame();
  int r = ble_gattc_write_flat(conn_handle, bridge->get_handle_data(),
                                frame.c_str(), frame.size(), gattc_write_cb, bridge);
  if (r != 0) {
    ESP_LOGW(TAG, "DATA WriteReq start failed: %d", r);
  } else {
    ESP_LOGI(TAG, "TX_CTL+DATA WriteReq OK (%u bytes payload)", (unsigned) frame.size());
  }
  return 0;
}

// ==================== RX_CTL poll callback ====================

// Result of one read of RX_CTL on a polling device: 4 bytes, big-endian length of the pending
// response, or 0 while there is none yet. A length is handed on exactly like a notification.
static int rx_poll_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                           struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  bridge->rx_poll_in_flight_ = false;
  if (error->status != 0 || !attr || !attr->om)
    return 0;
  if (OS_MBUF_PKTLEN(attr->om) != 4)
    return 0;
  std::string data(4, '\0');
  os_mbuf_copydata(attr->om, 0, 4, &data[0]);
  if (data == std::string(4, '\0'))
    return 0;
  bridge->queue_notify_(bridge->get_handle_rx(), data);
  return 0;
}

// ==================== RPC target diagnostic reads ====================

// Reads a few attributes the official app also reads and logs the ATT result of each. A Gen3
// device that answers "Unlikely Error" (0x10E) to all of them is not ready yet; one that only
// refuses TX_CTL is refusing that characteristic.
static int rpc_diag_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                            struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  if (error->status == BLE_HS_EDONE)
    return 0;
  char hex[40] = "";
  if (error->status == 0 && attr != nullptr && attr->om != nullptr) {
    uint8_t buf[16];
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    if (len > sizeof(buf)) len = sizeof(buf);
    os_mbuf_copydata(attr->om, 0, len, buf);
    for (uint16_t i = 0; i < len; i++) snprintf(hex + i * 2, 3, "%02x", buf[i]);
  }
  ESP_LOGI(TAG, "rpc: diag read handle=0x%04X status=%d data=%s", bridge->rpc_diag_handle_, error->status, hex);
  bridge->rpc_diag_next_();
  return 0;
}

// ==================== GATT Subscribe Callback ====================

static int gattc_subscribe_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                               struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  if (error->status == 0) {
    ESP_LOGI(TAG, "CCCD subscribe OK (handle=%d)", attr ? attr->handle : 0);
    vTaskDelay(pdMS_TO_TICKS(200));
    bridge->on_cccd_subscribed_();
  } else {
    ESP_LOGW(TAG, "CCCD subscribe failed (status=%d)", error->status);
  }
  return 0;
}

// ==================== GATT Discovery Callbacks ====================

static int gattc_chr_disc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                              const struct ble_gatt_chr *chr, void *arg);

static int gattc_mtu_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                         uint16_t mtu, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  if (error->status == 0) {
    ESP_LOGD(TAG, "MTU exchanged: %d", mtu);
  } else {
    ESP_LOGD(TAG, "MTU exchange failed (status=%d), using default", error->status);
  }
  bridge->nimble_discover_services_();
  return 0;
}

static int gattc_svc_disc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                              const struct ble_gatt_svc *svc, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  if (error->status == 0 && svc != nullptr) {
    char buf[BLE_UUID_STR_LEN];
    ble_uuid_to_str(&svc->uuid.u, buf);
    ESP_LOGD(TAG, "Service: %s handles=%d-%d", buf, svc->start_handle, svc->end_handle);
    if (strcmp(buf, "5f6d4f53-5f52-5043-5f53-56435f49445f") == 0) {
      bridge->rpc_svc_start_ = svc->start_handle;
      bridge->rpc_svc_end_   = svc->end_handle;
      ESP_LOGI(TAG, "mOS RPC service found: handles %d-%d", svc->start_handle, svc->end_handle);
    }
  } else if (error->status == BLE_HS_EDONE) {
    if (bridge->rpc_svc_start_ == 0) {
      if (!bridge->active_device_needs_rpc_channel()) {
        // Button / non-RPC device: skip service setup, go directly to CONNECTED.
        ESP_LOGD(TAG, "state: non_rpc service_discovery_done connected=true");
        bridge->set_state_(BridgeState::CONNECTED);
        if (bridge->active_device_) bridge->active_device_->on_connected();
      } else {
        ESP_LOGE(TAG, "mOS RPC service NOT found!");
      }
      return 0;
    }
    ESP_LOGD(TAG, "Discovering mOS RPC chars (handles %d-%d)...",
             bridge->rpc_svc_start_, bridge->rpc_svc_end_);
    int rc = ble_gattc_disc_all_chrs(conn_handle, bridge->rpc_svc_start_, bridge->rpc_svc_end_,
                                      gattc_chr_disc_cb, arg);
    if (rc != 0) ESP_LOGE(TAG, "Chr discovery failed: %d", rc);
  } else {
    ESP_LOGE(TAG, "Service discovery error: %d", error->status);
  }
  return 0;
}

static int gattc_chr_disc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                              const struct ble_gatt_chr *chr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  if (error->status == 0 && chr != nullptr) {
    char buf[BLE_UUID_STR_LEN];
    ble_uuid_to_str(&chr->uuid.u, buf);
    ESP_LOGV(TAG, "  RPC Char: def=%d val=%d props=0x%02x %s",
             chr->def_handle, chr->val_handle, chr->properties, buf);
    if (strcmp(buf, "5f6d4f53-5f52-5043-5f64-6174615f5f5f") == 0) {
      bridge->set_handle_data(chr->val_handle);
      ESP_LOGV(TAG, "  -> DATA handle = %d", chr->val_handle);
    } else if (strcmp(buf, "5f6d4f53-5f52-5043-5f72-785f63746c5f") == 0) {
      bridge->set_handle_rx(chr->val_handle);
      bridge->set_handle_cccd(chr->val_handle + 1);
      ESP_LOGV(TAG, "  -> RX_CTL handle = %d, CCCD = %d", chr->val_handle, chr->val_handle + 1);
    } else if (strcmp(buf, "5f6d4f53-5f52-5043-5f74-785f63746c5f") == 0) {
      bridge->set_handle_tx(chr->val_handle);
      ESP_LOGV(TAG, "  -> TX_CTL handle = %d", chr->val_handle);
    }
  } else if (error->status == BLE_HS_EDONE) {
    ESP_LOGV(TAG, "RPC chars done (data=%d rx=%d cccd=%d tx=%d)",
             bridge->get_handle_data(), bridge->get_handle_rx(),
             bridge->get_handle_cccd(), bridge->get_handle_tx());
    bridge->nimble_subscribe_notifications_();
  } else {
    ESP_LOGD(TAG, "Chr discovery error: %d", error->status);
  }
  return 0;
}

// ==================== Simple GATT Callbacks (for non-RPC devices) ====================

static int gatt_simple_write_cb(uint16_t, const struct ble_gatt_error *, struct ble_gatt_attr *, void *);
static int gatt_simple_read_cb(uint16_t, const struct ble_gatt_error *, struct ble_gatt_attr *, void *);

// Called when ble_gattc_disc_chrs_by_uuid() finds a characteristic or finishes.
static int gatt_disc_char_for_op_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                     const struct ble_gatt_chr *chr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  auto &op     = bridge->pending_gatt_op_;

  if (!op.active && !op.disc_in_progress)
    return 0;

  if (error->status == 0 && chr != nullptr) {
    if (op.disc_found) return 0;  // use only the first match
    op.disc_found = true;
    if (op.is_write) {
      // Choose write method by characteristic properties. Some chars (e.g. the
      // "Find my device"/locate trigger) only support Write Without Response, where
      // a Write Request would be rejected. Prefer Write-with-Response when available.
      // When the caller sets op.prefer_no_rsp we FORCE an ATT Write Command, even if
      // the char does not advertise WRITE_NO_RSP: the SBRC-005B passkey char advertises
      // only WRITE but applies the value without ever sending a Write Response, so a
      // Write Request just times out. (Result is verified afterwards via READ_KEY.)
      const bool has_write     = (chr->properties & BLE_GATT_CHR_PROP_WRITE) != 0;
      const bool has_write_nr  = (chr->properties & BLE_GATT_CHR_PROP_WRITE_NO_RSP) != 0;
      if (op.prefer_no_rsp || (has_write_nr && !has_write)) {
        int wr = ble_gattc_write_no_rsp_flat(conn_handle, chr->val_handle,
                                             op.write_data.data(), (uint16_t) op.write_data.size());
        ESP_LOGD(TAG, "gatt op: write_no_rsp handle=0x%04X rc=%d", chr->val_handle, wr);
        op.active = false;
        op.disc_in_progress = false;
        if (op.write_cb) op.write_cb(wr == 0);
      } else {
        ble_gattc_write_flat(conn_handle, chr->val_handle,
                             op.write_data.data(), (uint16_t) op.write_data.size(),
                             gatt_simple_write_cb, arg);
      }
    } else {
      ble_gattc_read(conn_handle, chr->val_handle, gatt_simple_read_cb, arg);
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (!op.disc_in_progress)
      return 0;
    op.disc_in_progress = false;
    if (!op.disc_found) {
      // Characteristic not found — report failure
      ESP_LOGD(TAG, "gatt op: characteristic not found");
      op.active = false;
      if (op.is_write) { if (op.write_cb) op.write_cb(false); }
      else             { if (op.read_cb)  op.read_cb(false, nullptr, 0); }
    }
    // If disc_found=true: write/read callback will handle completion.
  }
  return 0;
}

static int gatt_simple_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                   struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  auto &op     = bridge->pending_gatt_op_;
  if (!op.active) return 0;
  op.active = false;
  op.disc_in_progress = false;
  bool ok = (error->status == 0);
  ESP_LOGD(TAG, "gatt write cb: status=%d", error->status);
  if (op.write_cb) op.write_cb(ok);
  return 0;
}

static int gatt_simple_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                 struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  auto &op     = bridge->pending_gatt_op_;
  if (!op.active) return 0;
  op.active = false;
  op.disc_in_progress = false;

  if (error->status != 0 || !attr || !attr->om) {
    ESP_LOGD(TAG, "gatt read cb: status=%d", error->status);
    if (op.read_cb) op.read_cb(false, nullptr, 0);
    return 0;
  }

  uint16_t len = OS_MBUF_PKTLEN(attr->om);
  uint8_t  buf[64] = {};
  if (len > sizeof(buf)) len = sizeof(buf);
  os_mbuf_copydata(attr->om, 0, len, buf);
  ESP_LOGD(TAG, "gatt read cb: %d bytes", len);
  if (op.read_cb) op.read_cb(true, buf, len);
  return 0;
}

// ==================== ESPHome Lifecycle ====================

void ShellyBluBridge::setup() {
  g_instance = this;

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

void ShellyBluBridge::loop() {
  if (!this->nimble_synced_)
    return;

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

  // Dispatch BTHome data to matching devices. The lock covers one pop at a time and is gone
  // before the device runs: on_bthome_data() may call back into the bridge.
  uint32_t bthome_dropped = 0;
  while (true) {
    PendingBtHome item;
    {
      LockGuard guard(this->bthome_mutex_);
      if (this->bthome_queue_.empty()) {
        bthome_dropped = this->bthome_dropped_;
        this->bthome_dropped_ = 0;
        break;
      }
      item = std::move(this->bthome_queue_.front());
      this->bthome_queue_.pop_front();
    }
    item.device->on_bthome_data(item.data);
  }
  if (bthome_dropped != 0)
    ESP_LOGW(TAG, "bthome queue overflowed, dropped %u advertisement(s)", (unsigned) bthome_dropped);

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

  this->poll_rx_ctl_();

  // Generic RPC job: give up when it neither finishes nor fails by itself
  uint32_t now = millis();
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

  // Idle timeout
  this->check_idle_timeout_();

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
      if (!this->connection_queue_.empty()) {
        ESP_LOGI(TAG, "Error recovery: processing queued connection request(s)");
        this->connect_next_in_queue_();
      }
    }
  }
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
  uint32_t request_start = millis();
  
  // Already connected/connecting to this device — it can send immediately via loop()
  if (active_device_ == device &&
      (state_ == BridgeState::CONNECTED   || state_ == BridgeState::CONNECTING ||
       state_ == BridgeState::ENCRYPTING  || state_ == BridgeState::DISCOVERING ||
       state_ == BridgeState::SUBSCRIBING)) {
        ESP_LOGD("-> ShellyBluBridge <-","Return Status == %s",bridge_state_to_str(state_));
    return;
  }
  // Already in queue
  for (auto *d : connection_queue_) {
    if (d == device) { 
      ESP_LOGD(TAG, "Device already in queue (state=%s)", bridge_state_to_str(this->state_));
      // Queue entry exists but bridge is currently idle/scanning: kick queue processing.
      if (this->state_ == BridgeState::IDLE || this->state_ == BridgeState::SCANNING) {
        ESP_LOGI(TAG, "Queue contains pending device while idle/scanning, connecting now");
        this->connect_next_in_queue_();
      }
      return; 
    }
  }
  
  const uint8_t *m = device->get_mac();
  ESP_LOGD(TAG, "timing: request_connection ms=%u mac=%s",
           (unsigned) request_start, format_mac(m).c_str());
  
  connection_queue_.push_back(device);

  // Start immediately if idle
  if (state_ == BridgeState::IDLE || state_ == BridgeState::SCANNING)
    this->connect_next_in_queue_();
}

void ShellyBluBridge::connect_next_in_queue_() {
  if (connection_queue_.empty()) {
    this->set_state_(BridgeState::IDLE);
    this->nimble_start_scan_();
    return;
  }
  active_device_ = connection_queue_.front();
  connection_queue_.pop_front();
  this->nimble_connect_(active_device_);
}

// ==================== NimBLE GATT helpers ====================

void ShellyBluBridge::nimble_exchange_mtu_() {
  ESP_LOGD(TAG, "ble: mtu_exchange_start");
  this->set_state_(BridgeState::DISCOVERING);
  int rc = ble_gattc_exchange_mtu(this->conn_handle_, gattc_mtu_cb, this);
  if (rc != 0) {
    ESP_LOGD(TAG, "MTU exchange start failed: %d, proceeding with discovery", rc);
    this->nimble_discover_services_();
  }
}

void ShellyBluBridge::nimble_discover_services_() {
  ESP_LOGD(TAG, "ble: service_discovery_start");
  // Reset service handles before new discovery
  this->rpc_svc_start_ = 0;
  this->rpc_svc_end_   = 0;
  int rc = ble_gattc_disc_all_svcs(this->conn_handle_, gattc_svc_disc_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "Service discovery start failed: %d, subscribing directly", rc);
    this->nimble_subscribe_notifications_();
  }
}

void ShellyBluBridge::nimble_subscribe_notifications_() {
  if (this->active_device_ != nullptr && this->active_device_->rpc_poll_response()) {
    ESP_LOGD(TAG, "ble: subscribe_notifications skipped poll_rx_ctl=true");
    this->on_cccd_subscribed_();
    return;
  }
  ESP_LOGD(TAG, "ble: subscribe_notifications cccd_handle=%d", this->current_handle_cccd_);
  this->set_state_(BridgeState::SUBSCRIBING);

  uint8_t val[2] = {0x03, 0x00};
  int rc = ble_gattc_write_flat(this->conn_handle_, this->current_handle_cccd_,
                                 val, sizeof(val), gattc_subscribe_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "CCCD write failed: %d", rc);
    this->set_state_(BridgeState::ERROR);
  }
}

void ShellyBluBridge::gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len,
                                       GattWriteCallback cb, bool prefer_no_rsp) {
  if (pending_gatt_op_.disc_in_progress || pending_gatt_op_.active) {
    ESP_LOGW(TAG, "gatt_write_char: previous gatt op still in progress");
    if (cb) cb(false);
    return;
  }
  pending_gatt_op_.active     = true;
  pending_gatt_op_.disc_found = false;
  pending_gatt_op_.disc_in_progress = true;
  pending_gatt_op_.is_write   = true;
  pending_gatt_op_.prefer_no_rsp = prefer_no_rsp;
  pending_gatt_op_.write_data.assign(data, data + len);
  pending_gatt_op_.write_cb   = std::move(cb);
  pending_gatt_op_.read_cb    = nullptr;

  ble_uuid128_t uuid;
  uuid.u.type = BLE_UUID_TYPE_128;
  memcpy(uuid.value, uuid128_le, 16);

  int rc = ble_gattc_disc_chrs_by_uuid(conn_handle_, 1, 0xFFFF, &uuid.u,
                                        gatt_disc_char_for_op_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_write_char: disc_chrs_by_uuid failed: %d", rc);
    pending_gatt_op_.active = false;
    pending_gatt_op_.disc_in_progress = false;
    if (cb) cb(false);
  }
}

void ShellyBluBridge::gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb) {
  if (pending_gatt_op_.disc_in_progress || pending_gatt_op_.active) {
    ESP_LOGW(TAG, "gatt_read_char: previous gatt op still in progress");
    if (cb) cb(false, nullptr, 0);
    return;
  }
  pending_gatt_op_.active     = true;
  pending_gatt_op_.disc_found = false;
  pending_gatt_op_.disc_in_progress = true;
  pending_gatt_op_.is_write   = false;
  pending_gatt_op_.prefer_no_rsp = false;
  pending_gatt_op_.write_data.clear();
  pending_gatt_op_.read_cb    = std::move(cb);
  pending_gatt_op_.write_cb   = nullptr;

  ble_uuid128_t uuid;
  uuid.u.type = BLE_UUID_TYPE_128;
  memcpy(uuid.value, uuid128_le, 16);

  int rc = ble_gattc_disc_chrs_by_uuid(conn_handle_, 1, 0xFFFF, &uuid.u,
                                        gatt_disc_char_for_op_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_read_char: disc_chrs_by_uuid failed: %d", rc);
    pending_gatt_op_.active = false;
    pending_gatt_op_.disc_in_progress = false;
    if (cb) cb(false, nullptr, 0);
  }
}

void ShellyBluBridge::on_cccd_subscribed_() {
  this->set_state_(BridgeState::CONNECTED);
  if (active_device_)
    active_device_->on_connected();
}

void ShellyBluBridge::queue_notify_(uint16_t handle, const std::string &data) {
  LockGuard guard(this->notify_mutex_);
  if (this->notify_queue_.size() >= NOTIFY_QUEUE_MAX) {
    this->notify_queue_.pop_front();
    this->notify_dropped_++;
  }
  this->notify_queue_.push_back({handle, data});
}

// ==================== RPC Transport ====================

void ShellyBluBridge::send_rpc(const std::string &method, const std::string &params, RpcCallback callback) {
  std::string frame = this->build_rpc_frame_(method, params);
  ESP_LOGD(TAG, "rpc: tx id=%u method=%s bytes=%u", (unsigned) (this->next_rpc_id_ - 1), method.c_str(), (unsigned) frame.size());

  PendingRpc pending;
  pending.id       = this->next_rpc_id_ - 1;
  pending.callback = std::move(callback);
  pending.sent_at  = millis();
  this->pending_rpcs_.push_back(pending);
  this->last_activity_ = millis();

  this->send_rpc_frame_(frame);
}

void ShellyBluBridge::send_rpc_frame_(const std::string &frame) {
  this->pending_tx_frame_ = frame;
  this->rpc_tx_done_ = false;
  this->rx_poll_in_flight_ = false;
  this->last_rx_poll_ms_ = millis();
  this->tx_ctl_retries_ = 0;
  // A frame carrying a "pass" field holds a credential (WiFi.SetConfig): log its size only.
  const bool secret = frame.find("\"pass\"") != std::string::npos;
  ESP_LOGD(TAG, "rpc: frame_tx len=%u tx_ctl_handle=%d data_handle=%d payload=%.120s%s",
           (unsigned) frame.size(), this->current_handle_tx_, this->current_handle_data_,
           secret ? "<redacted>" : frame.c_str(), (!secret && frame.size() > 120) ? "..." : "");
  this->write_tx_ctl_();
}

void ShellyBluBridge::write_tx_ctl_() {
  const uint32_t len = static_cast<uint32_t>(this->pending_tx_frame_.size());
  uint8_t len4[4] = {
      static_cast<uint8_t>((len >> 24) & 0xff),
      static_cast<uint8_t>((len >> 16) & 0xff),
      static_cast<uint8_t>((len >> 8)  & 0xff),
      static_cast<uint8_t>( len        & 0xff),
  };
  int r = ble_gattc_write_flat(this->conn_handle_, this->current_handle_tx_,
                                len4, 4, tx_ctl_write_cb, this);
  if (r != 0)
    ESP_LOGW(TAG, "TX_CTL WriteReq start failed: %d", r);
}

// ATT "Unlikely Error" (0x0E, reported as 0x10E) is what a Gen3 device answers while it is
// still busy right after connecting. Try again shortly; any other failure, or running out of
// tries, fails the pending call at once instead of leaving it to the 15 s timeout.
void ShellyBluBridge::on_tx_ctl_failed_(int status) {
  if (status == 0x10E && this->tx_ctl_retries_ < 3) {
    this->tx_ctl_retries_++;
    ESP_LOGI(TAG, "rpc: tx_ctl busy, retry %u/3 in 500 ms", (unsigned) this->tx_ctl_retries_);
    this->set_timeout("tx_ctl_retry", 500, [this]() {
      if (this->state_ == BridgeState::CONNECTED && this->conn_handle_ != 0xFFFF && !this->pending_rpcs_.empty())
        this->write_tx_ctl_();
    });
    return;
  }
  this->defer([this, status]() {
    std::vector<PendingRpc> failed;
    failed.swap(this->pending_rpcs_);
    for (auto &rpc : failed) {
      if (rpc.callback) rpc.callback(false, str_sprintf("tx_ctl write failed status=%d", status));
    }
  });
}

std::string ShellyBluBridge::build_rpc_frame_(const std::string &method, const std::string &params) {
  uint32_t id = this->next_rpc_id_++;
  if (params.empty())
    return str_sprintf("{\"id\":%u,\"method\":\"%s\",\"src\":\"shelly-app\"}", id, method.c_str());
  return str_sprintf("{\"id\":%u,\"method\":\"%s\",\"params\":%s,\"src\":\"shelly-app\"}", id, method.c_str(),
                     params.c_str());
}

void ShellyBluBridge::dispatch_rpc_response_(const std::string &json) {
  size_t id_key = json.find("\"id\":");
  if (id_key == std::string::npos) {
    ESP_LOGW(TAG, "RPC response has no id");
    return;
  }
  uint32_t id = atoi(json.c_str() + id_key + 5);

  for (auto it = this->pending_rpcs_.begin(); it != this->pending_rpcs_.end(); ++it) {
    if (it->id == id) {
      bool success = json.find("\"error\"") == std::string::npos;
      ESP_LOGD(TAG, "rpc: response id=%u success=%s", (unsigned) id, success ? "yes" : "no");
      RpcCallback cb = std::move(it->callback);
      this->pending_rpcs_.erase(it);  // erase BEFORE callback (callback may push_back)
      if (cb) cb(success, json);
      return;
    }
  }
  ESP_LOGW(TAG, "No pending request for RPC id %u", (unsigned) id);
}

// ==================== Generic RPC ====================

void ShellyBluRpcTarget::on_connected() { this->bridge_->on_rpc_target_connected(); }
void ShellyBluRpcTarget::on_disconnected() { this->bridge_->on_rpc_target_disconnected(); }

void ShellyBluBridge::rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params,
                               RpcCallback callback) {
  RpcJob job;
  memcpy(job.mac, mac, 6);
  job.method = method;
  job.params = params;
  job.callback = std::move(callback);
  this->rpc_queue_.push_back(std::move(job));
  ESP_LOGD(TAG, "rpc: call queued method=%s queue=%u", method.c_str(), (unsigned) this->rpc_queue_.size());
  this->start_next_rpc_job_();
}

void ShellyBluBridge::start_next_rpc_job_() {
  if (this->rpc_job_active_ || this->rpc_queue_.empty())
    return;
  this->rpc_cur_ = std::move(this->rpc_queue_.front());
  this->rpc_queue_.pop_front();
  this->rpc_timed_out_ = false;
  this->rpc_job_seq_ = this->rpc_job_seq_ + 1;
  this->rpc_job_started_ms_ = millis();
  this->rpc_job_active_ = true;

  const uint8_t *m = this->rpc_cur_.mac;
  this->rpc_target_.set_mac_address(m[0], m[1], m[2], m[3], m[4], m[5]);
  this->rpc_target_.set_bridge(this);
  this->rpc_target_.set_active(true);
  ESP_LOGI(TAG, "rpc: job start mac=%s method=%s, waiting for its advertisement",
           format_mac(this->rpc_target_.get_mac()).c_str(), this->rpc_cur_.method.c_str());
  // Connect once the scan has heard the device: that also gives the address type, and a
  // device that is out of range or busy shows up as "not seen" instead of a blind timeout.
  this->rpc_waiting_adv_ = true;
  this->rpc_seen_count_ = 0;
  if (this->state_ == BridgeState::IDLE)
    this->nimble_start_scan_();
}

void ShellyBluBridge::finish_rpc_job_(uint32_t seq, bool ok, const std::string &result) {
  this->defer([this, seq, ok, result]() {
    if (!this->rpc_job_active_ || seq != this->rpc_job_seq_)
      return;
    this->rpc_job_active_ = false;
    this->rpc_waiting_adv_ = false;
    this->rpc_target_.set_active(false);
    // Still waiting for its turn (never got to connect): take it out of the queue
    for (auto it = this->connection_queue_.begin(); it != this->connection_queue_.end(); ++it) {
      if (*it == &this->rpc_target_) {
        this->connection_queue_.erase(it);
        break;
      }
    }
    ESP_LOGI(TAG, "rpc: job done method=%s success=%s", this->rpc_cur_.method.c_str(), ok ? "yes" : "no");
    RpcCallback cb = std::move(this->rpc_cur_.callback);
    this->rpc_cur_ = RpcJob();
    if (cb)
      cb(ok, result);
    this->start_next_rpc_job_();
  });
}

void ShellyBluBridge::on_rpc_target_connected() {
  if (!this->rpc_job_active_) {
    this->disconnect_();  // the job ended while we were connecting
    return;
  }
  const uint32_t seq = this->rpc_job_seq_;
  // The official app writes about 430 ms after connecting, after a connection update; a Gen3
  // device is still busy with its own post-connect work before that.
  this->set_timeout("rpc_target_send", RPC_TARGET_SEND_DELAY_MS, [this, seq]() {
    if (!this->rpc_job_active_ || seq != this->rpc_job_seq_ || this->conn_handle_ == 0xFFFF)
      return;
    struct ble_gap_upd_params upd = {};
    upd.itvl_min = 24;
    upd.itvl_max = 40;
    upd.latency = 0;
    upd.supervision_timeout = 500;
    int rc = ble_gap_update_params(this->conn_handle_, &upd);
    ESP_LOGD(TAG, "rpc: conn_update rc=%d", rc);
    this->rpc_diag_step_ = 0;
    this->rpc_diag_next_();
  });
}

// Walks a short list of reads (device name, appearance, RX_CTL), then sends the call.
void ShellyBluBridge::rpc_diag_next_() {
  const uint16_t handles[] = {3, 5, this->current_handle_rx_};
  if (this->rpc_diag_step_ < 3 && this->conn_handle_ != 0xFFFF) {
    this->rpc_diag_handle_ = handles[this->rpc_diag_step_++];
    int rc = ble_gattc_read(this->conn_handle_, this->rpc_diag_handle_, rpc_diag_read_cb, this);
    if (rc == 0)
      return;
    ESP_LOGW(TAG, "rpc: diag read start failed rc=%d", rc);
  }
  this->rpc_diag_step_ = 3;
  this->defer([this]() { this->rpc_send_current_(); });
}

void ShellyBluBridge::rpc_send_current_() {
  if (!this->rpc_job_active_ || this->conn_handle_ == 0xFFFF)
    return;
  const uint32_t seq = this->rpc_job_seq_;
  this->send_rpc(this->rpc_cur_.method, this->rpc_cur_.params, [this, seq](bool ok, const std::string &json) {
    if (!this->rpc_job_active_ || seq != this->rpc_job_seq_)
      return;
    // Keep the result and let the disconnect event deliver it: the next job must not start
    // while this connection is still up.
    this->rpc_cur_.has_result = true;
    this->rpc_cur_.result_ok = ok;
    this->rpc_cur_.result = json;
    this->disconnect_();
  });
}

void ShellyBluBridge::on_rpc_target_disconnected() {
  if (!this->rpc_job_active_)
    return;
  if (this->rpc_cur_.has_result) {
    this->finish_rpc_job_(this->rpc_job_seq_, this->rpc_cur_.result_ok, this->rpc_cur_.result);
  } else {
    this->finish_rpc_job_(this->rpc_job_seq_, false,
                          this->rpc_timed_out_ ? "timeout" : "disconnected before response");
  }
}

// Reads RX_CTL on devices that do not notify. See ShellyBluDevice::rpc_poll_response().
void ShellyBluBridge::poll_rx_ctl_() {
  if (this->state_ != BridgeState::CONNECTED || this->active_device_ == nullptr ||
      !this->active_device_->rpc_poll_response() || this->pending_rpcs_.empty() || !this->rpc_tx_done_ ||
      this->rpc_read_in_flight_ || this->rx_poll_in_flight_)
    return;
  const uint32_t now = millis();
  if (now - this->last_rx_poll_ms_ < RPC_POLL_INTERVAL_MS)
    return;
  this->last_rx_poll_ms_ = now;
  this->rx_poll_in_flight_ = true;
  int rc = ble_gattc_read(this->conn_handle_, this->current_handle_rx_, rx_poll_read_cb, this);
  if (rc != 0) {
    ESP_LOGD(TAG, "rx_ctl poll start failed: %d", rc);
    this->rx_poll_in_flight_ = false;
  }
}

// ==================== State Machine ====================

void ShellyBluBridge::set_state_(BridgeState new_state) {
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

// ==================== Shelly manufacturer data ====================

// Advertising/scan-response manufacturer data of a Shelly BLU device:
//   A9 0B                 MFID 0x0BA9 (Allterco), little endian
//   01 <flags u16 le>     block 0x01: bit0 discoverable … bit4 pairing mode
//   0B <model u16 le>     block 0x0B: model id
//   0A <mac[6]>           block 0x0A: MAC, little endian
// The blocks carry no length byte, so unknown block ids end the walk.
static const uint8_t SHELLY_MFG_ID_LO = 0xA9;
static const uint8_t SHELLY_MFG_ID_HI = 0x0B;

static bool is_shelly_mfg_data(const uint8_t *data, uint8_t len) {
  return data != nullptr && len >= 2 && data[0] == SHELLY_MFG_ID_LO &&
         data[1] == SHELLY_MFG_ID_HI;
}

static uint8_t shelly_mfg_block_len(uint8_t block_id) {
  switch (block_id) {
    case 0x01: return 2;  // flags
    case 0x0A: return 6;  // MAC
    case 0x0B: return 2;  // model id
    default:   return 0;  // unknown: length is not derivable, stop here
  }
}

// Walks the blocks once and hands back whichever of them are present. The flags and the
// model id sit in the same payload, so reading them separately would walk it twice.
struct ShellyMfgInfo {
  bool     has_flags = false;
  uint16_t flags     = 0;
  bool     has_model = false;
  uint16_t model_id  = 0;
};

static bool shelly_mfg_parse(const uint8_t *data, uint8_t len, ShellyMfgInfo *out) {
  if (!is_shelly_mfg_data(data, len))
    return false;
  for (uint8_t i = 2; i < len;) {
    const uint8_t block_id = data[i];
    const uint8_t block_len = shelly_mfg_block_len(block_id);
    if (block_len == 0 || i + 1 + block_len > len)
      break;  // unknown block: the rest is unparsable, but what we have is still good
    const uint16_t le16 = (uint16_t) data[i + 1] | ((uint16_t) data[i + 2] << 8);
    if (block_id == 0x01) {
      out->has_flags = true;
      out->flags = le16;
    } else if (block_id == 0x0B) {
      out->has_model = true;
      out->model_id = le16;
    }
    i += 1 + block_len;
  }
  return out->has_flags || out->has_model;
}

const ShellyModel *shelly_model_by_id(uint16_t id) {
  for (const auto &m : SHELLY_MODELS) {
    if (m.id == id)
      return &m;
  }
  return nullptr;
}

// ==================== Global pairing ====================

void ShellyBluBridge::publish_pair_status_(const char *status) {
  if (pair_status_sensor_ != nullptr)
    pair_status_sensor_->publish_state(status);
}

void ShellyBluBridge::start_global_pairing() {
  if (pairing_window_open_) {
    ESP_LOGW(TAG, "pair: already waiting for a device");
    return;
  }
  pairing_window_open_ = true;
  pairing_window_until_ms_ = millis() + GLOBAL_PAIR_WINDOW_MS;
  unknown_reported_.clear();

  ESP_LOGW(TAG, "%s", "==================================================");
  ESP_LOGE(TAG, "   >>>  PUT A DEVICE INTO PAIRING MODE NOW  <<<");
  ESP_LOGW(TAG, "   hold its button until it enters pairing mode");
  ESP_LOGW(TAG, "   the bridge works out which device it is and pairs it");
  ESP_LOGW(TAG, "   %us left", (unsigned) (GLOBAL_PAIR_WINDOW_MS / 1000));
  ESP_LOGW(TAG, "%s", "==================================================");
  publish_pair_status_("Waiting for a device");
  this->report_pairing_started();
}

void ShellyBluBridge::report_pairing_started() {
  if (this->pairing_active_)
    return;
  this->pairing_active_ = true;
  this->pairing_started_cb_.call();
}

void ShellyBluBridge::report_pairing_finished(bool success) {
  // Deliberately fires for every device, not only the ones the global button started: a
  // single place to hang a notification on is the point, and it saves tracking who was up.
  this->pairing_active_ = false;
  pairing_finished_cb_.call(success);
}

void ShellyBluBridge::close_pairing_window_(const char *status) {
  pairing_window_open_ = false;
  pairing_window_until_ms_ = 0;
  unknown_reported_.clear();
  publish_pair_status_(status);
}

void ShellyBluBridge::claim_pairing_window_(ShellyBluDevice *device, uint16_t model_id) {
  // First device to raise the flag wins; later ones in the same window are ignored.
  if (!pairing_window_open_ || pending_pair_device_ != nullptr)
    return;
  pending_pair_device_ = device;
  pending_pair_model_ = model_id;
}

void ShellyBluBridge::report_unknown_device_(const uint8_t *addr, uint16_t model_id) {
  for (const auto &seen : unknown_reported_) {
    if (memcmp(seen.addr, addr, 6) == 0)
      return;  // already named this one in the current window
  }
  UnknownDevice entry;
  memcpy(entry.addr, addr, 6);
  entry.model_id = model_id;
  unknown_reported_.push_back(entry);
  portENTER_CRITICAL(&this->unknown_mux_);
  unknown_queue_.push_back(entry);
  portEXIT_CRITICAL(&this->unknown_mux_);
}

void ShellyBluBridge::drain_unknown_queue_() {
  while (true) {
    UnknownDevice entry;
    portENTER_CRITICAL(&this->unknown_mux_);
    if (unknown_queue_.empty()) {
      portEXIT_CRITICAL(&this->unknown_mux_);
      return;
    }
    entry = unknown_queue_.front();
    unknown_queue_.pop_front();
    portEXIT_CRITICAL(&this->unknown_mux_);

    const ShellyModel *model = shelly_model_by_id(entry.model_id);
    // Reported, never paired. There is no key of ours to push — the device generates its
    // own after the passkey write and we only read it back — and without a YAML entry
    // there would be no component to store it in and no entities for its values.
    ESP_LOGW(TAG, "%s", "==================================================");
    ESP_LOGE(TAG, "   ***  UNKNOWN DEVICE IN PAIRING MODE  ***");
    if (model != nullptr) {
      ESP_LOGW(TAG, "   %s — %s (%s)", format_mac(entry.addr).c_str(), model->sku,
               model->name);
    } else {
      ESP_LOGW(TAG, "   %s — unknown model id 0x%04X",
               format_mac(entry.addr).c_str(), entry.model_id);
    }
    ESP_LOGW(TAG, "   not configured in this YAML — add it, then pair again");
    ESP_LOGW(TAG, "%s", "==================================================");
    publish_pair_status_(model != nullptr ? model->sku : "Unknown device");
  }
}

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
      found->set_addr_type(desc.addr.type);
      found->set_last_adv_seen_ms(millis());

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
      struct ble_hs_adv_fields fields;
      if (ble_hs_adv_parse_fields(&fields, desc.data, desc.length_data) == 0) {
        BtHomeData parsed;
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
          found->on_shelly_adv_flags(info.flags);
        }
        // MIC failures are forwarded too, so a device can surface "wrong bindkey"
        // instead of silently going quiet. on_bthome_data() must check data.valid.
        if (parsed.valid || parsed.mic_failed) {
          LockGuard guard(this->bthome_mutex_);
          if (this->bthome_queue_.size() >= BTHOME_QUEUE_MAX) {
            this->bthome_queue_.pop_front();
            this->bthome_dropped_++;
          }
          this->bthome_queue_.push_back({found, parsed});
        }
      }

      // Auto-connect if device needs a connection
      if (this->state_ == BridgeState::IDLE || this->state_ == BridgeState::SCANNING) {
        if (found->needs_connection()) {
          ESP_LOGD(TAG, "state: device_needs_connection=true connecting=true");
          this->request_connection(found);
        }
      }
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

