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

#include <array>
#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// GATT discovery, subscribe and simple read/write callbacks, plus the NimBLE GATT helpers.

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

  // End of procedure (or an error): the discovery is over whatever the operation did meanwhile.
  if (error->status != 0)
    bridge->gatt_disc_pending_ = false;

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

static const uint8_t GATT_DISC_WAIT_MAX_TRIES = 100;
static const uint32_t GATT_DISC_WAIT_MS = 25;

void ShellyBluBridge::gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len,
                                       GattWriteCallback cb, bool prefer_no_rsp) {
  this->gatt_write_char_(uuid128_le, data, len, std::move(cb), prefer_no_rsp, 0);
}

void ShellyBluBridge::gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb) {
  this->gatt_read_char_(uuid128_le, std::move(cb), 0);
}

void ShellyBluBridge::gatt_write_char_(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len,
                                        GattWriteCallback cb, bool prefer_no_rsp, uint8_t attempt) {
  if (gatt_disc_pending_ && !pending_gatt_op_.active && attempt < GATT_DISC_WAIT_MAX_TRIES) {
    std::array<uint8_t, 16> uuid_copy{};
    memcpy(uuid_copy.data(), uuid128_le, 16);
    std::vector<uint8_t> data_copy(data, data + len);
    this->set_timeout(GATT_DISC_WAIT_MS, [this, uuid_copy, data_copy, cb, prefer_no_rsp, attempt]() mutable {
      this->gatt_write_char_(uuid_copy.data(), data_copy.data(), (uint16_t) data_copy.size(), std::move(cb),
                             prefer_no_rsp, attempt + 1);
    });
    return;
  }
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

  gatt_disc_pending_ = true;
  int rc = ble_gattc_disc_chrs_by_uuid(conn_handle_, 1, 0xFFFF, &uuid.u,
                                        gatt_disc_char_for_op_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_write_char: disc_chrs_by_uuid failed: %d", rc);
    gatt_disc_pending_ = false;
    pending_gatt_op_.active = false;
    pending_gatt_op_.disc_in_progress = false;
    if (cb) cb(false);
  }
}

void ShellyBluBridge::gatt_read_char_(const uint8_t uuid128_le[16], GattReadCallback cb, uint8_t attempt) {
  if (gatt_disc_pending_ && !pending_gatt_op_.active && attempt < GATT_DISC_WAIT_MAX_TRIES) {
    std::array<uint8_t, 16> uuid_copy{};
    memcpy(uuid_copy.data(), uuid128_le, 16);
    this->set_timeout(GATT_DISC_WAIT_MS, [this, uuid_copy, cb, attempt]() mutable {
      this->gatt_read_char_(uuid_copy.data(), std::move(cb), attempt + 1);
    });
    return;
  }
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

  gatt_disc_pending_ = true;
  int rc = ble_gattc_disc_chrs_by_uuid(conn_handle_, 1, 0xFFFF, &uuid.u,
                                        gatt_disc_char_for_op_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_read_char: disc_chrs_by_uuid failed: %d", rc);
    gatt_disc_pending_ = false;
    pending_gatt_op_.active = false;
    pending_gatt_op_.disc_in_progress = false;
    if (cb) cb(false, nullptr, 0);
  }
}

// ==================== Read by UUID (one ATT Read By Type request) ====================

static int gatt_read_by_uuid_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                struct ble_gatt_attr *attr, void *arg) {
  auto *bridge = static_cast<ShellyBluBridge *>(arg);
  auto &r      = bridge->pending_read_uuid_;
  if (!r.active)
    return 0;
  if (error->status == 0) {
    // One callback per match; keep the first.
    if (!r.got && attr != nullptr && attr->om != nullptr) {
      uint16_t len = OS_MBUF_PKTLEN(attr->om);
      if (len > sizeof(r.buf))
        len = sizeof(r.buf);
      os_mbuf_copydata(attr->om, 0, len, r.buf);
      r.len = len;
      r.got = true;
    }
    return 0;
  }
  // BLE_HS_EDONE (end of the request) or an error: the procedure is over. Take the callback out first,
  // so it may start the next operation.
  r.active = false;
  GattReadCallback cb = std::move(r.cb);
  r.cb = nullptr;
  const bool ok = r.got;
  ESP_LOGD(TAG, "gatt read_by_uuid: %s len=%u status=%d", ok ? "ok" : "no match", (unsigned) r.len, error->status);
  if (cb)
    cb(ok, ok ? r.buf : nullptr, ok ? r.len : 0);
  return 0;
}

static void gatt_read_by_uuid_start(ShellyBluBridge *bridge, const ble_uuid_t *uuid, GattReadCallback cb) {
  auto &r = bridge->pending_read_uuid_;
  if (r.active || bridge->pending_gatt_op_.active || bridge->pending_gatt_op_.disc_in_progress) {
    ESP_LOGW(TAG, "gatt_read_uuid: previous gatt op still in progress");
    if (cb)
      cb(false, nullptr, 0);
    return;
  }
  r.active = true;
  r.got    = false;
  r.len    = 0;
  r.cb     = std::move(cb);
  int rc = ble_gattc_read_by_uuid(bridge->get_conn_handle(), 1, 0xFFFF, uuid, gatt_read_by_uuid_cb, bridge);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_read_uuid: ble_gattc_read_by_uuid failed: %d", rc);
    r.active = false;
    GattReadCallback failed = std::move(r.cb);
    r.cb = nullptr;
    if (failed)
      failed(false, nullptr, 0);
  }
}

void ShellyBluBridge::gatt_read_uuid16(uint16_t uuid16, GattReadCallback cb) {
  ble_uuid16_t uuid = BLE_UUID16_INIT(uuid16);
  gatt_read_by_uuid_start(this, &uuid.u, std::move(cb));
}

void ShellyBluBridge::gatt_read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb) {
  ble_uuid128_t uuid;
  uuid.u.type = BLE_UUID_TYPE_128;
  memcpy(uuid.value, uuid128_le, 16);
  gatt_read_by_uuid_start(this, &uuid.u, std::move(cb));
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

}  // namespace esphome::shelly_blu_bridge
