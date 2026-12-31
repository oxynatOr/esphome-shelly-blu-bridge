#include "gatt_client.h"
#include "esphome/core/log.h"

#include "nimble_includes.h"

#include <array>
#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// ==================== Simple GATT Callbacks (for non-RPC devices) ====================

static int gatt_simple_write_cb(uint16_t, const struct ble_gatt_error *, struct ble_gatt_attr *, void *);
static int gatt_simple_read_cb(uint16_t, const struct ble_gatt_error *, struct ble_gatt_attr *, void *);

// Called when ble_gattc_disc_chrs_by_uuid() finds a characteristic or finishes.
static int gatt_disc_char_for_op_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                    const struct ble_gatt_chr *chr, void *arg) {
  auto *gatt = static_cast<GattClient *>(arg);
  auto &op = gatt->op;

  // End of procedure (or an error): the discovery is over whatever the operation did meanwhile.
  if (error->status != 0)
    gatt->disc_pending = false;

  if (!op.active && !op.disc_in_progress)
    return 0;

  if (error->status == 0 && chr != nullptr) {
    if (op.disc_found)
      return 0;  // use only the first match
    op.disc_found = true;
    if (op.is_write) {
      // Choose write method by characteristic properties. Some chars (e.g. the
      // "Find my device"/locate trigger) only support Write Without Response, where
      // a Write Request would be rejected. Prefer Write-with-Response when available.
      // When the caller sets op.prefer_no_rsp we FORCE an ATT Write Command, even if
      // the char does not advertise WRITE_NO_RSP: the SBRC-005B passkey char advertises
      // only WRITE but applies the value without ever sending a Write Response, so a
      // Write Request just times out. (Result is verified afterwards via READ_KEY.)
      const bool has_write = (chr->properties & BLE_GATT_CHR_PROP_WRITE) != 0;
      const bool has_write_nr = (chr->properties & BLE_GATT_CHR_PROP_WRITE_NO_RSP) != 0;
      if (op.prefer_no_rsp || (has_write_nr && !has_write)) {
        int wr = ble_gattc_write_no_rsp_flat(conn_handle, chr->val_handle, op.write_data.data(),
                                             (uint16_t) op.write_data.size());
        ESP_LOGD(TAG, "gatt op: write_no_rsp handle=0x%04X rc=%d", chr->val_handle, wr);
        op.active = false;
        op.disc_in_progress = false;
        if (op.write_cb)
          op.write_cb(wr == 0);
      } else {
        const int wr = ble_gattc_write_flat(conn_handle, chr->val_handle, op.write_data.data(),
                                            (uint16_t) op.write_data.size(), gatt_simple_write_cb, arg);
        if (wr != 0) {
          // No callback will come: end the operation here, or every later one is refused as "in progress".
          ESP_LOGW(TAG, "gatt op: write start failed rc=%d", wr);
          op.active = false;
          op.disc_in_progress = false;
          if (op.write_cb)
            op.write_cb(false);
        }
      }
    } else {
      const int rr = ble_gattc_read(conn_handle, chr->val_handle, gatt_simple_read_cb, arg);
      if (rr != 0) {
        ESP_LOGW(TAG, "gatt op: read start failed rc=%d", rr);
        op.active = false;
        op.disc_in_progress = false;
        if (op.read_cb)
          op.read_cb(false, nullptr, 0);
      }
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
      if (op.is_write) {
        if (op.write_cb)
          op.write_cb(false);
      } else {
        if (op.read_cb)
          op.read_cb(false, nullptr, 0);
      }
    }
    // If disc_found=true: write/read callback will handle completion.
  }
  return 0;
}

static int gatt_simple_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                struct ble_gatt_attr *attr, void *arg) {
  auto *gatt = static_cast<GattClient *>(arg);
  auto &op = gatt->op;
  if (!op.active)
    return 0;
  op.active = false;
  op.disc_in_progress = false;
  bool ok = (error->status == 0);
  ESP_LOGD(TAG, "gatt write cb: status=%d", error->status);
  if (op.write_cb)
    op.write_cb(ok);
  return 0;
}

static int gatt_simple_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                               void *arg) {
  auto *gatt = static_cast<GattClient *>(arg);
  auto &op = gatt->op;
  if (!op.active)
    return 0;
  op.active = false;
  op.disc_in_progress = false;

  if (error->status != 0 || !attr || !attr->om) {
    ESP_LOGD(TAG, "gatt read cb: status=%d", error->status);
    if (op.read_cb)
      op.read_cb(false, nullptr, 0);
    return 0;
  }

  uint16_t len = OS_MBUF_PKTLEN(attr->om);
  uint8_t buf[64] = {};
  if (len > sizeof(buf))
    len = sizeof(buf);
  os_mbuf_copydata(attr->om, 0, len, buf);
  ESP_LOGD(TAG, "gatt read cb: %d bytes", len);
  if (op.read_cb)
    op.read_cb(true, buf, len);
  return 0;
}

// ==================== Write / read by discovered characteristic ====================

static const uint8_t GATT_DISC_WAIT_MAX_TRIES = 100;
static const uint32_t GATT_DISC_WAIT_MS = 25;

void GattClient::write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                            bool prefer_no_rsp) {
  this->write_char_(uuid128_le, data, len, std::move(cb), prefer_no_rsp, 0);
}

void GattClient::read_char(const uint8_t uuid128_le[16], GattReadCallback cb) {
  this->read_char_(uuid128_le, std::move(cb), 0);
}

void GattClient::write_char_(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                             bool prefer_no_rsp, uint8_t attempt) {
  if (this->disc_pending && !this->op.active && attempt < GATT_DISC_WAIT_MAX_TRIES) {
    std::array<uint8_t, 16> uuid_copy{};
    memcpy(uuid_copy.data(), uuid128_le, 16);
    std::vector<uint8_t> data_copy(data, data + len);
    this->host_.gatt_after(GATT_DISC_WAIT_MS, [this, uuid_copy, data_copy, cb, prefer_no_rsp, attempt]() mutable {
      this->write_char_(uuid_copy.data(), data_copy.data(), (uint16_t) data_copy.size(), std::move(cb),
                        prefer_no_rsp, attempt + 1);
    });
    return;
  }
  if (this->op.disc_in_progress || this->op.active) {
    ESP_LOGW(TAG, "gatt_write_char: previous gatt op still in progress");
    if (cb)
      cb(false);
    return;
  }
  this->op.active = true;
  this->op.disc_found = false;
  this->op.disc_in_progress = true;
  this->op.is_write = true;
  this->op.prefer_no_rsp = prefer_no_rsp;
  this->op.write_data.assign(data, data + len);
  this->op.write_cb = std::move(cb);
  this->op.read_cb = nullptr;

  ble_uuid128_t uuid;
  uuid.u.type = BLE_UUID_TYPE_128;
  memcpy(uuid.value, uuid128_le, 16);

  this->disc_pending = true;
  int rc = ble_gattc_disc_chrs_by_uuid(this->host_.gatt_conn_handle(), 1, 0xFFFF, &uuid.u, gatt_disc_char_for_op_cb,
                                       this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_write_char: disc_chrs_by_uuid failed: %d", rc);
    this->disc_pending = false;
    this->op.active = false;
    this->op.disc_in_progress = false;
    if (this->op.write_cb)
      this->op.write_cb(false);
  }
}

void GattClient::read_char_(const uint8_t uuid128_le[16], GattReadCallback cb, uint8_t attempt) {
  if (this->disc_pending && !this->op.active && attempt < GATT_DISC_WAIT_MAX_TRIES) {
    std::array<uint8_t, 16> uuid_copy{};
    memcpy(uuid_copy.data(), uuid128_le, 16);
    this->host_.gatt_after(GATT_DISC_WAIT_MS, [this, uuid_copy, cb, attempt]() mutable {
      this->read_char_(uuid_copy.data(), std::move(cb), attempt + 1);
    });
    return;
  }
  if (this->op.disc_in_progress || this->op.active) {
    ESP_LOGW(TAG, "gatt_read_char: previous gatt op still in progress");
    if (cb)
      cb(false, nullptr, 0);
    return;
  }
  this->op.active = true;
  this->op.disc_found = false;
  this->op.disc_in_progress = true;
  this->op.is_write = false;
  this->op.prefer_no_rsp = false;
  this->op.write_data.clear();
  this->op.read_cb = std::move(cb);
  this->op.write_cb = nullptr;

  ble_uuid128_t uuid;
  uuid.u.type = BLE_UUID_TYPE_128;
  memcpy(uuid.value, uuid128_le, 16);

  this->disc_pending = true;
  int rc = ble_gattc_disc_chrs_by_uuid(this->host_.gatt_conn_handle(), 1, 0xFFFF, &uuid.u, gatt_disc_char_for_op_cb,
                                       this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_read_char: disc_chrs_by_uuid failed: %d", rc);
    this->disc_pending = false;
    this->op.active = false;
    this->op.disc_in_progress = false;
    if (this->op.read_cb)
      this->op.read_cb(false, nullptr, 0);
  }
}

// ==================== Read by UUID (one ATT Read By Type request) ====================

static int gatt_read_by_uuid_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                struct ble_gatt_attr *attr, void *arg) {
  auto *gatt = static_cast<GattClient *>(arg);
  auto &r = gatt->read_uuid;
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

void GattClient::read_by_uuid_start_(const void *uuid_ptr, GattReadCallback cb, uint8_t attempt) {
  const auto *uuid = static_cast<const ble_uuid_t *>(uuid_ptr);
  auto &r = this->read_uuid;
  if (this->disc_pending && !this->op.active && attempt < GATT_DISC_WAIT_MAX_TRIES) {
    ble_uuid_any_t uuid_copy;
    ble_uuid_copy(&uuid_copy, uuid);
    this->host_.gatt_after(GATT_DISC_WAIT_MS, [this, uuid_copy, cb, attempt]() mutable {
      this->read_by_uuid_start_(&uuid_copy.u, std::move(cb), attempt + 1);
    });
    return;
  }
  if (r.active || this->op.active || this->op.disc_in_progress) {
    ESP_LOGW(TAG, "gatt_read_uuid: previous gatt op still in progress");
    if (cb)
      cb(false, nullptr, 0);
    return;
  }
  r.active = true;
  r.got = false;
  r.len = 0;
  r.cb = std::move(cb);
  int rc = ble_gattc_read_by_uuid(this->host_.gatt_conn_handle(), 1, 0xFFFF, uuid, gatt_read_by_uuid_cb, this);
  if (rc != 0) {
    ESP_LOGW(TAG, "gatt_read_uuid: ble_gattc_read_by_uuid failed: %d", rc);
    r.active = false;
    GattReadCallback failed = std::move(r.cb);
    r.cb = nullptr;
    if (failed)
      failed(false, nullptr, 0);
  }
}

void GattClient::read_uuid16(uint16_t uuid16, GattReadCallback cb) {
  ble_uuid16_t uuid = BLE_UUID16_INIT(uuid16);
  this->read_by_uuid_start_(&uuid.u, std::move(cb), 0);
}

void GattClient::read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb) {
  ble_uuid128_t uuid;
  uuid.u.type = BLE_UUID_TYPE_128;
  memcpy(uuid.value, uuid128_le, 16);
  this->read_by_uuid_start_(&uuid.u, std::move(cb), 0);
}

void GattClient::on_link_down() {
  this->disc_pending = false;  // the discovery died with the link
  this->read_uuid.active = false;
  this->read_uuid.cb = nullptr;
  this->op.active = false;
  this->op.disc_found = false;
  this->op.disc_in_progress = false;
}

}  // namespace esphome::shelly_blu_bridge
