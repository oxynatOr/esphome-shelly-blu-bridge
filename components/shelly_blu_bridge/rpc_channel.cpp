#include "rpc_channel.h"
#include "shelly_blu_bridge.h"
#include "const.h"
#include "common_format.h"
#include "rpc_frame.h"
#include "hci_log_dump.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include "nimble_includes.h"

#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// mOS RPC over GATT: read/write callbacks, transport, and the generic one-shot RPC jobs.

// ==================== GATT Read Callback ====================

// TRV uses a streaming FIFO: each Read Request returns the next chunk.
// We re-issue reads until accumulated bytes >= expected_response_len (signalled via rx_ctl notify).
static int gattc_read_data_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                       void *arg) {
  auto *rpc = static_cast<RpcChannel *>(arg);
  // In every exit below the buffer is emptied before the flag goes down: the flag is what lets
  // loop() start the next read, and that read clears and refills the same string.
  if (error->status != 0) {
    ESP_LOGE(TAG, "DATA read failed (status=%d)", error->status);
    rpc->rx_accumulated.clear();
    rpc->read_in_flight = false;
    return 0;
  }
  if (!attr || !attr->om) {
    ESP_LOGV(TAG, "DATA read: no data in callback");
    rpc->rx_accumulated.clear();
    rpc->read_in_flight = false;
    return 0;
  }

  uint16_t len = OS_MBUF_PKTLEN(attr->om);
  std::string chunk(len, '\0');
  os_mbuf_copydata(attr->om, 0, len, &chunk[0]);
  rpc->rx_accumulated += chunk;

  uint32_t got = (uint32_t) rpc->rx_accumulated.size();
  uint32_t want = rpc->expected_response_len;
  ESP_LOGD(TAG, "RX DATA chunk %u bytes, total %u/%u", len, (unsigned) got, (unsigned) want);

  // An empty chunk means the device has nothing more to give: reading on would loop for ever.
  if (got < want && len == 0)
    want = got;

  if (got < want) {
    int rc = ble_gattc_read(conn_handle, rpc->host().host_handle_data(), gattc_read_data_cb, rpc);
    if (rc != 0) {
      ESP_LOGE(TAG, "DATA re-read failed (%d), dispatching %u/%u bytes", rc, (unsigned) got, (unsigned) want);
      rpc->host().host_queue_notify(rpc->host().host_handle_data(), rpc->rx_accumulated);
      rpc->rx_accumulated.clear();
      rpc->read_in_flight = false;
    }
    return 0;
  }

  ESP_LOGD(TAG, "RX DATA complete (%u bytes): %.200s%s", (unsigned) got, rpc->rx_accumulated.c_str(),
           got > 200 ? "..." : "");
  rpc->host().host_queue_notify(rpc->host().host_handle_data(), rpc->rx_accumulated);
  rpc->rx_accumulated.clear();
  rpc->read_in_flight = false;
  return 0;
}

// ==================== GATT Write Callbacks ====================

static int gattc_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                          void *arg) {
  if (error->status == 0) {
    ESP_LOGD(TAG, "rpc: data_write_ok frame_sent=true");
    if (arg != nullptr)
      static_cast<RpcChannel *>(arg)->tx_done = true;
  } else {
    ESP_LOGD(TAG, "DATA write failed (status=%d)", error->status);
  }
  return 0;
}

static int tx_ctl_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                           void *arg) {
  auto *rpc = static_cast<RpcChannel *>(arg);
  if (error->status != 0) {
    ESP_LOGW(TAG, "TX_CTL WriteReq failed (status=%d)", error->status);
    rpc->on_tx_ctl_failed(error->status);
    return 0;
  }
  rpc->tx_ctl_retries = 0;
  const std::string &frame = rpc->pending_tx_frame();
  int r = ble_gattc_write_flat(conn_handle, rpc->host().host_handle_data(), frame.c_str(), frame.size(),
                               gattc_write_cb, rpc);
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
static int rx_poll_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                           void *arg) {
  auto *rpc = static_cast<RpcChannel *>(arg);
  rpc->poll_in_flight = false;
  if (error->status != 0 || !attr || !attr->om)
    return 0;
  if (OS_MBUF_PKTLEN(attr->om) != 4)
    return 0;
  std::string data(4, '\0');
  os_mbuf_copydata(attr->om, 0, 4, &data[0]);
  if (data == std::string(4, '\0'))
    return 0;
  rpc->host().host_queue_notify(rpc->host().host_handle_rx(), data);
  return 0;
}

// ==================== RPC target diagnostic reads ====================

// Reads a few attributes the official app also reads and logs the ATT result of each. A Gen3
// device that answers "Unlikely Error" (0x10E) to all of them is not ready yet; one that only
// refuses TX_CTL is refusing that characteristic.
static int rpc_diag_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                            void *arg) {
  auto *rpc = static_cast<RpcChannel *>(arg);
  if (error->status == BLE_HS_EDONE)
    return 0;
  char hex[40] = "";
  if (error->status == 0 && attr != nullptr && attr->om != nullptr) {
    uint8_t buf[16];
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    if (len > sizeof(buf))
      len = sizeof(buf);
    os_mbuf_copydata(attr->om, 0, len, buf);
    for (uint16_t i = 0; i < len; i++)
      snprintf(hex + i * 2, 3, "%02x", buf[i]);
  }
  ESP_LOGI(TAG, "rpc: diag read handle=0x%04X status=%d data=%s", rpc->diag_handle, error->status, hex);
  rpc->diag_next();
  return 0;
}

// ==================== RPC Transport ====================

void RpcChannel::send_rpc(const std::string &method, const std::string &params, RpcCallback callback) {
  std::string frame = this->build_frame_(method, params);
  ESP_LOGD(TAG, "rpc: tx id=%u method=%s bytes=%u", (unsigned) (this->next_id_ - 1), method.c_str(),
           (unsigned) frame.size());

  PendingRpc pending;
  pending.id = this->next_id_ - 1;
  pending.callback = std::move(callback);
  pending.sent_at = millis();
  pending.link_gen = this->link_gen_.load();
  this->pending_.push_back(std::move(pending));
  this->host_.host_touch_activity();

  this->send_frame_(frame);
}

void RpcChannel::send_frame_(const std::string &frame) {
  this->pending_tx_frame_ = frame;
  this->tx_done = false;
  this->poll_in_flight = false;
  this->last_rx_poll_ms_ = millis();
  this->tx_ctl_retries = 0;
  // A frame carrying a "pass" field holds a credential (WiFi.SetConfig): log its size only.
  const bool secret = frame.find("\"pass\"") != std::string::npos;
  ESP_LOGD(TAG, "rpc: frame_tx len=%u tx_ctl_handle=%d data_handle=%d payload=%.120s%s", (unsigned) frame.size(),
           this->host_.host_handle_tx(), this->host_.host_handle_data(), secret ? "<redacted>" : frame.c_str(),
           (!secret && frame.size() > 120) ? "..." : "");
  this->write_tx_ctl();
}

void RpcChannel::write_tx_ctl() {
  const uint32_t len = static_cast<uint32_t>(this->pending_tx_frame_.size());
  uint8_t len4[4] = {
      static_cast<uint8_t>((len >> 24) & 0xff),
      static_cast<uint8_t>((len >> 16) & 0xff),
      static_cast<uint8_t>((len >> 8) & 0xff),
      static_cast<uint8_t>(len & 0xff),
  };
  int r = ble_gattc_write_flat(this->host_.host_conn_handle(), this->host_.host_handle_tx(), len4, 4,
                               tx_ctl_write_cb, this);
  if (r != 0)
    ESP_LOGW(TAG, "TX_CTL WriteReq start failed: %d", r);
}

// ATT "Unlikely Error" (0x0E, reported as 0x10E) is what a Gen3 device answers while it is
// still busy right after connecting. Try again shortly; any other failure, or running out of
// tries, fails the pending call at once instead of leaving it to the 15 s timeout.
void RpcChannel::on_tx_ctl_failed(int status) {
  if (status == 0x10E && this->tx_ctl_retries < 3) {
    this->tx_ctl_retries++;
    ESP_LOGI(TAG, "rpc: tx_ctl busy, retry %u/3 in 500 ms", (unsigned) this->tx_ctl_retries);
    this->host_.host_set_timeout("tx_ctl_retry", 500, [this]() {
      if (this->host_.host_is_connected() && this->host_.host_conn_handle() != 0xFFFF && !this->pending_.empty())
        this->write_tx_ctl();
    });
    return;
  }
  this->host_.host_defer([this, status]() {
    std::vector<PendingRpc> failed;
    failed.swap(this->pending_);
    for (auto &rpc : failed) {
      if (rpc.callback)
        rpc.callback(false, str_sprintf("tx_ctl write failed status=%d", status));
    }
  });
}

std::string RpcChannel::build_frame_(const std::string &method, const std::string &params) {
  return rpc_build_frame(this->next_id_++, method, params);
}

void RpcChannel::dispatch_response_(const std::string &json) {
  size_t id_key = json.find("\"id\":");
  if (id_key == std::string::npos) {
    ESP_LOGW(TAG, "RPC response has no id");
    return;
  }
  uint32_t id = atoi(json.c_str() + id_key + 5);

  for (auto it = this->pending_.begin(); it != this->pending_.end(); ++it) {
    if (it->id == id) {
      // A failure carries a top-level "error" instead of "result". A key called "error" inside a result must not
      // turn a success into a failure, so only an "error" ahead of any "result" counts.
      const size_t error_pos = json.find("\"error\"");
      const size_t result_pos = json.find("\"result\"");
      const bool success = error_pos == std::string::npos || (result_pos != std::string::npos && result_pos < error_pos);
      ESP_LOGD(TAG, "rpc: response id=%u success=%s", (unsigned) id, success ? "yes" : "no");
      RpcCallback cb = std::move(it->callback);
      this->pending_.erase(it);  // erase BEFORE callback (callback may push_back)
      if (cb)
        cb(success, json);
      return;
    }
  }
  ESP_LOGW(TAG, "No pending request for RPC id %u", (unsigned) id);
}

// A notification of RX_CTL starts a data read, a notification of DATA is an RPC response.
void RpcChannel::on_notify(uint16_t handle, const std::string &data) {
  if (handle == this->host_.host_handle_rx() && data.size() == 4) {
    uint32_t resp_len = ((uint32_t) (uint8_t) data[0] << 24) | ((uint32_t) (uint8_t) data[1] << 16) |
                        ((uint32_t) (uint8_t) data[2] << 8) | (uint32_t) (uint8_t) data[3];
    if (resp_len > RPC_MAX_RESPONSE_BYTES) {
      ESP_LOGW(TAG, "rpc: response of %u bytes announced, more than the %u allowed, ignored", (unsigned) resp_len,
               (unsigned) RPC_MAX_RESPONSE_BYTES);
      return;
    }
    if (this->read_in_flight) {
      ESP_LOGD(TAG, "rx_ctl duplicate ignored (accumulating %u/%u)", (unsigned) this->rx_accumulated.size(),
               (unsigned) this->expected_response_len);
    } else {
      ESP_LOGD(TAG, "rpc: rx_len=%u read_data_char=true", (unsigned) resp_len);
      this->expected_response_len = resp_len;
      this->rx_accumulated.clear();
      this->read_in_flight = true;
      int rc = ble_gattc_read(this->host_.host_conn_handle(), this->host_.host_handle_data(), gattc_read_data_cb,
                              this);
      if (rc != 0) {
        ESP_LOGD(TAG, "DATA read start failed: %d", rc);
        this->read_in_flight = false;
      }
    }
  } else if (handle == this->host_.host_handle_data()) {
    ESP_LOGD(TAG, "RX JSON (%u bytes)", (unsigned) data.size());
    this->dispatch_response_(data);
  }
}

void RpcChannel::on_disconnect() {
  this->poll_in_flight = false;
  this->read_in_flight = false;

  // NimBLE task: do not touch the pending list from here. The calls sent on this connection are failed
  // on the ESPHome thread; one sent on a later connection is left alone (link_gen).
  this->link_gen_.fetch_add(1);
  this->host_.host_defer([this]() { this->fail_stale_(); });
}

void RpcChannel::fail_stale_() {
  const uint32_t gen = this->link_gen_.load();
  std::vector<PendingRpc> failed;
  for (auto it = this->pending_.begin(); it != this->pending_.end();) {
    if (it->link_gen != gen) {
      failed.push_back(std::move(*it));
      it = this->pending_.erase(it);
    } else {
      ++it;
    }
  }
  // Callbacks last: they may send a new call, which changes pending_.
  for (auto &rpc : failed) {
    if (rpc.callback)
      rpc.callback(false, "");
  }
}

void RpcChannel::reset_service() {
  this->svc_start = 0;
  this->svc_end = 0;
}

// Time out the running generic RPC job and any pending RPC that never got its answer.
void RpcChannel::check_timeouts(uint32_t now) {
  // Generic RPC job: give up when it neither finishes nor fails by itself
  if (this->job_active_ && !this->timed_out_ && now - this->job_started_ms_ > RPC_JOB_TIMEOUT_MS) {
    ESP_LOGW(TAG, "rpc: job timed out method=%s", this->cur_.method.c_str());
    this->timed_out_ = true;
    if (this->host_.host_conn_handle() != 0xFFFF && this->target_is(this->host_.host_active_device())) {
      // The outcome is reported when the disconnect event arrives, like every other one
      this->host_.host_disconnect();
    } else {
      this->finish_job_(this->job_seq_, false,
                        this->waiting_adv_ ? "device not seen advertising" : "timeout");
    }
  }

  // RPC timeouts
  // Collect first, call afterwards: a callback may send a new call and change pending_.
  std::vector<RpcCallback> expired;
  for (auto it = this->pending_.begin(); it != this->pending_.end();) {
    if (now - it->sent_at > RPC_TIMEOUT_MS) {
      ESP_LOGW(TAG, "RPC %u timed out", (unsigned) it->id);
      expired.push_back(std::move(it->callback));
      it = this->pending_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto &cb : expired) {
    if (cb)
      cb(false, "");
  }
}

// ==================== Generic RPC ====================

void ShellyBluRpcTarget::on_connected() { this->bridge_->on_rpc_target_connected(); }
void ShellyBluRpcTarget::on_disconnected() { this->bridge_->on_rpc_target_disconnected(); }

void RpcChannel::rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params,
                          RpcCallback callback) {
  RpcJob job;
  memcpy(job.mac, mac, 6);
  job.method = method;
  job.params = params;
  job.callback = std::move(callback);
  this->queue_.push_back(std::move(job));
  ESP_LOGD(TAG, "rpc: call queued method=%s queue=%u", method.c_str(), (unsigned) this->queue_.size());
  this->start_next_job_();
}

void RpcChannel::start_next_job_() {
  if (this->job_active_ || this->queue_.empty())
    return;
  this->cur_ = std::move(this->queue_.front());
  this->queue_.pop_front();
  this->timed_out_ = false;
  this->job_seq_ = this->job_seq_ + 1;
  this->job_started_ms_ = millis();
  this->job_active_ = true;

  const uint8_t *m = this->cur_.mac;
  this->target_.set_mac_address(m[0], m[1], m[2], m[3], m[4], m[5]);
  this->target_.set_bridge(this->bridge_);
  this->target_.set_active(true);
  ESP_LOGI(TAG, "rpc: job start mac=%s method=%s, waiting for its advertisement",
           format_mac(this->target_.get_mac()).c_str(), this->cur_.method.c_str());
  // Connect once the scan has heard the device: that also gives the address type, and a
  // device that is out of range or busy shows up as "not seen" instead of a blind timeout.
  this->waiting_adv_ = true;
  this->seen_count_ = 0;
  if (this->host_.host_is_idle())
    this->host_.host_start_scan();
}

void RpcChannel::finish_job_(uint32_t seq, bool ok, const std::string &result) {
  this->host_.host_defer([this, seq, ok, result]() {
    if (!this->job_active_ || seq != this->job_seq_)
      return;
    this->job_active_ = false;
    this->waiting_adv_ = false;
    this->target_.set_active(false);
    // Still waiting for its turn (never got to connect): take it out of the queue
    this->host_.host_drop_queued(&this->target_);
    ESP_LOGI(TAG, "rpc: job done method=%s success=%s", this->cur_.method.c_str(), ok ? "yes" : "no");
    dump_hci_log();  // only with CONFIG_BT_HCI_LOG_DEBUG_EN, see docs/debugging.md
    RpcCallback cb = std::move(this->cur_.callback);
    this->cur_ = RpcJob();
    if (cb)
      cb(ok, result);
    this->start_next_job_();
  });
}

void RpcChannel::on_connect_failed() {
  if (this->job_active_)
    this->finish_job_(this->job_seq_, false, "connect failed");
}

void RpcChannel::target_seen(uint8_t addr_type, uint32_t now_ms) {
  this->waiting_adv_ = false;
  this->target_.set_addr_type(addr_type);
  this->target_.set_last_adv_seen_ms(now_ms);
  this->host_.host_request_connection(&this->target_);
}

bool RpcChannel::note_other_device(const uint8_t *addr) {
  for (uint8_t i = 0; i < this->seen_count_; i++) {
    if (memcmp(this->seen_[i], addr, 6) == 0)
      return false;
  }
  if (this->seen_count_ >= SEEN_MAX)
    return false;
  memcpy(this->seen_[this->seen_count_++], addr, 6);
  return true;
}

void RpcChannel::on_target_connected() {
  if (!this->job_active_) {
    this->host_.host_disconnect();  // the job ended while we were connecting
    return;
  }
  const uint32_t seq = this->job_seq_;
  // The official app writes about 430 ms after connecting, after a connection update; a Gen3
  // device is still busy with its own post-connect work before that.
  this->host_.host_set_timeout("rpc_target_send", RPC_TARGET_SEND_DELAY_MS, [this, seq]() {
    if (!this->job_active_ || seq != this->job_seq_ || this->host_.host_conn_handle() == 0xFFFF)
      return;
    struct ble_gap_upd_params upd = {};
    upd.itvl_min = 24;
    upd.itvl_max = 40;
    upd.latency = 0;
    upd.supervision_timeout = 500;
    int rc = ble_gap_update_params(this->host_.host_conn_handle(), &upd);
    ESP_LOGD(TAG, "rpc: conn_update rc=%d", rc);
    this->diag_step = 0;
    this->diag_next();
  });
}

// Walks a short list of reads (device name, appearance, RX_CTL), then sends the call.
void RpcChannel::diag_next() {
  const uint16_t handles[] = {3, 5, this->host_.host_handle_rx()};
  if (this->diag_step < 3 && this->host_.host_conn_handle() != 0xFFFF) {
    this->diag_handle = handles[this->diag_step++];
    int rc = ble_gattc_read(this->host_.host_conn_handle(), this->diag_handle, rpc_diag_read_cb, this);
    if (rc == 0)
      return;
    ESP_LOGW(TAG, "rpc: diag read start failed rc=%d", rc);
  }
  this->diag_step = 3;
  this->host_.host_defer([this]() { this->send_current_(); });
}

void RpcChannel::send_current_() {
  if (!this->job_active_ || this->host_.host_conn_handle() == 0xFFFF)
    return;
  const uint32_t seq = this->job_seq_;
  this->send_rpc(this->cur_.method, this->cur_.params, [this, seq](bool ok, const std::string &json) {
    if (!this->job_active_ || seq != this->job_seq_)
      return;
    // Keep the result and let the disconnect event deliver it: the next job must not start
    // while this connection is still up.
    this->cur_.has_result = true;
    this->cur_.result_ok = ok;
    this->cur_.result = json;
    this->host_.host_disconnect();
  });
}

void RpcChannel::on_target_disconnected() {
  if (!this->job_active_)
    return;
  if (this->cur_.has_result) {
    this->finish_job_(this->job_seq_, this->cur_.result_ok, this->cur_.result);
  } else {
    this->finish_job_(this->job_seq_, false, this->timed_out_ ? "timeout" : "disconnected before response");
  }
}

// Reads RX_CTL on devices that do not notify. See ShellyBluDevice::rpc_poll_response().
void RpcChannel::poll_rx_ctl() {
  ShellyBluDevice *active = this->host_.host_active_device();
  if (!this->host_.host_is_connected() || active == nullptr || !active->rpc_poll_response() ||
      this->pending_.empty() || !this->tx_done || this->read_in_flight || this->poll_in_flight)
    return;
  const uint32_t now = millis();
  if (now - this->last_rx_poll_ms_ < RPC_POLL_INTERVAL_MS)
    return;
  this->last_rx_poll_ms_ = now;
  this->poll_in_flight = true;
  int rc = ble_gattc_read(this->host_.host_conn_handle(), this->host_.host_handle_rx(), rx_poll_read_cb, this);
  if (rc != 0) {
    ESP_LOGD(TAG, "rx_ctl poll start failed: %d", rc);
    this->poll_in_flight = false;
  }
}

}  // namespace esphome::shelly_blu_bridge
