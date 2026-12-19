#include "shelly_blu_bridge.h"
#include "const.h"
#include "common_format.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include "nimble_includes.h"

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
    bridge->on_cccd_written_();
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
      bridge->rpc().svc_start = svc->start_handle;
      bridge->rpc().svc_end   = svc->end_handle;
      ESP_LOGI(TAG, "mOS RPC service found: handles %d-%d", svc->start_handle, svc->end_handle);
    }
  } else if (error->status == BLE_HS_EDONE) {
    if (bridge->rpc().svc_start == 0) {
      if (!bridge->active_device_needs_rpc_channel()) {
        // Button / non-RPC device: skip service setup, go directly to CONNECTED.
        ESP_LOGD(TAG, "state: non_rpc service_discovery_done connected=true");
        bridge->conn().set_state(BridgeState::CONNECTED);
        if (bridge->conn().active_device) bridge->conn().active_device->on_connected();
      } else {
        ESP_LOGE(TAG, "mOS RPC service NOT found!");
      }
      return 0;
    }
    ESP_LOGD(TAG, "Discovering mOS RPC chars (handles %d-%d)...",
             bridge->rpc().svc_start, bridge->rpc().svc_end);
    int rc = ble_gattc_disc_all_chrs(conn_handle, bridge->rpc().svc_start, bridge->rpc().svc_end,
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

// ==================== NimBLE GATT helpers ====================

void ShellyBluBridge::nimble_exchange_mtu_() {
  ESP_LOGD(TAG, "ble: mtu_exchange_start");
  conn_.set_state(BridgeState::DISCOVERING);
  int rc = ble_gattc_exchange_mtu(conn_.conn_handle, gattc_mtu_cb, this);
  if (rc != 0) {
    ESP_LOGD(TAG, "MTU exchange start failed: %d, proceeding with discovery", rc);
    this->nimble_discover_services_();
  }
}

void ShellyBluBridge::nimble_discover_services_() {
  ESP_LOGD(TAG, "ble: service_discovery_start");
  // Reset service handles before new discovery
  rpc_.reset_service();
  int rc = ble_gattc_disc_all_svcs(conn_.conn_handle, gattc_svc_disc_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "Service discovery start failed: %d, subscribing directly", rc);
    this->nimble_subscribe_notifications_();
  }
}

void ShellyBluBridge::nimble_subscribe_notifications_() {
  if (conn_.active_device != nullptr && conn_.active_device->rpc_poll_response()) {
    ESP_LOGD(TAG, "ble: subscribe_notifications skipped poll_rx_ctl=true");
    this->on_cccd_subscribed_();
    return;
  }
  ESP_LOGD(TAG, "ble: subscribe_notifications cccd_handle=%d", this->current_handle_cccd_);
  conn_.set_state(BridgeState::SUBSCRIBING);

  uint8_t val[2] = {0x03, 0x00};
  int rc = ble_gattc_write_flat(conn_.conn_handle, this->current_handle_cccd_,
                                 val, sizeof(val), gattc_subscribe_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "CCCD write failed: %d", rc);
    conn_.set_state(BridgeState::ERROR);
  }
}

void ShellyBluBridge::gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len,
                                      GattWriteCallback cb, bool prefer_no_rsp) {
  gatt_.write_char(uuid128_le, data, len, std::move(cb), prefer_no_rsp);
}

void ShellyBluBridge::gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb) {
  gatt_.read_char(uuid128_le, std::move(cb));
}

void ShellyBluBridge::gatt_read_uuid16(uint16_t uuid16, GattReadCallback cb) { gatt_.read_uuid16(uuid16, std::move(cb)); }

void ShellyBluBridge::gatt_read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb) {
  gatt_.read_uuid128(uuid128_le, std::move(cb));
}

// Gives the device a moment after the CCCD write. Not inside the NimBLE host task: a delay there stalls the
// whole stack. The timer is cancelled on disconnect.
void ShellyBluBridge::on_cccd_written_() {
  this->set_timeout("cccd_settle", 200, [this]() {
    if (conn_.conn_handle != 0xFFFF && conn_.state == BridgeState::SUBSCRIBING)
      this->on_cccd_subscribed_();
  });
}

void ShellyBluBridge::on_cccd_subscribed_() {
  conn_.set_state(BridgeState::CONNECTED);
  if (conn_.active_device)
    conn_.active_device->on_connected();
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
