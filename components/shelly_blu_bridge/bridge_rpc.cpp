#include "shelly_blu_bridge.h"
#include "bridge_internal.h"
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

// mOS RPC over GATT: read/write callbacks, transport, and the generic one-shot RPC jobs.


// ==================== GATT Read Callback ====================

// TRV uses a streaming FIFO: each Read Request returns the next chunk.
// We re-issue reads until accumulated bytes >= expected_response_len_ (signalled via rx_ctl notify).
int gattc_read_data_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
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
    {
      LockGuard guard(this->connection_mutex_);
      for (auto it = this->connection_queue_.begin(); it != this->connection_queue_.end(); ++it) {
        if (*it == &this->rpc_target_) {
          this->connection_queue_.erase(it);
          break;
        }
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

}  // namespace esphome::shelly_blu_bridge
