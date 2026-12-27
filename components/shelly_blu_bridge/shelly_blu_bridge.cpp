#include "shelly_blu_bridge.h"
#include "const.h"
#include "common_format.h"
#ifdef SHELLY_BLU_THREAD_CHECKS
#include "esp_timer.h"
#endif
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include <cstring>


namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// ==================== ESPHome Lifecycle ====================

void ShellyBluBridge::setup() {
#ifdef SHELLY_BLU_THREAD_CHECKS
  thread_check_init();
#endif

  ESP_LOGI(TAG, "ShellyBluBridge initializing (NimBLE), %u devices registered",
           (unsigned) devices_.size());

  if (!nimble_.start())
    return;
}

// Everything a device does about an advertisement runs here, in this order: its pairing-mode flags, its
// BTHome frame, then the decision to connect. The NimBLE task only parses and queues. The lock covers one
// pop at a time and is gone before the device runs, because the device may call back into the bridge.
void ShellyBluBridge::drain_adv_queue_() {
  uint32_t dropped = 0;
  while (true) {
    PendingBtHome item;
    {
      LockGuard guard(this->bthome_mutex_);
      if (this->bthome_queue_.empty()) {
        dropped = this->bthome_dropped_;
        this->bthome_dropped_ = 0;
        break;
      }
      item = std::move(this->bthome_queue_.front());
      this->bthome_queue_.pop_front();
    }
#ifdef SHELLY_BLU_THREAD_CHECKS
    thread_check_latency((uint32_t) esp_timer_get_time() - item.enq_us);
#endif
    ShellyBluDevice *device = item.device;
    device->set_addr_type(item.addr_type);
    device->set_last_adv_seen_ms(item.seen_ms);
    if (item.has_flags)
      device->on_shelly_adv_flags(item.flags);
    if (item.has_data) {
      if (item.data.valid && !bthome_is_trusted(item.data, device->get_encryption_key() != nullptr))
        device->on_unencrypted_frame(item.data);
      else
        device->on_bthome_data(item.data);
    }
    if (conn_.state == BridgeState::IDLE || conn_.state == BridgeState::SCANNING) {
      if (device->needs_connection()) {
        ESP_LOGD(TAG, "state: device_needs_connection=true connecting=true");
        this->request_connection(device);
      }
    }
  }
  if (dropped != 0)
    ESP_LOGW(TAG, "advertisement queue overflowed, dropped %u entr%s", (unsigned) dropped, dropped == 1 ? "y" : "ies");
}

void ShellyBluBridge::start_global_pairing() {
  if (pairing_.open_window())
    this->report_pairing_started();
}

void ShellyBluBridge::report_pairing_started() { pairing_.report_started(); }

void ShellyBluBridge::report_pairing_finished(bool success) { pairing_.report_finished(success); }

// Work through the notifications the NimBLE task queued: RX_CTL lengths start a data read, data frames are RPC responses.
void ShellyBluBridge::drain_notify_queue_() {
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

    // A device's config carries its location (coordinates): log only the length of such an answer.
    if (data.find("\"location\":") != std::string::npos) {
      ESP_LOGI(TAG, "NOTIFY handle=%d len=%d: (not shown, contains the location)", handle, (int) data.size());
    } else {
      ESP_LOGI(TAG, "NOTIFY handle=%d len=%d: %.120s%s",
               handle, (int) data.size(), data.c_str(), data.size() > 120 ? "..." : "");
    }

    rpc_.on_notify(handle, data);
  }

  if (notify_dropped != 0)
    ESP_LOGW(TAG, "notify queue overflowed, dropped %u notification(s)", (unsigned) notify_dropped);
}

void ShellyBluBridge::loop() {
#ifdef SHELLY_BLU_THREAD_CHECKS
  thread_check_tick();
  ThreadCheckLoopScope loop_scope;
#endif
  if (!nimble_.synced())
    return;

  // First, so a device has seen its pairing-mode flags before the pairing below starts it.
  this->drain_adv_queue_();
  SHELLY_BLU_LOOP_MARK(0);

  this->run_pairing_();

  SHELLY_BLU_LOOP_MARK(1);

  this->drain_notify_queue_();

  SHELLY_BLU_LOOP_MARK(2);
  rpc_.poll_rx_ctl();

  const uint32_t now = millis();
  this->check_rpc_timeouts_(now);

  SHELLY_BLU_LOOP_MARK(3);

  // Idle timeout
  conn_.check_idle_timeout();
  SHELLY_BLU_LOOP_MARK(4);

  conn_.check_health(now);
}

void ShellyBluBridge::dump_config() {
  ESP_LOGCONFIG(TAG, "ShellyBluBridge (NimBLE), %u device(s):", (unsigned) devices_.size());
  for (auto *d : devices_) {
    const uint8_t *m = d->get_mac();
    ESP_LOGCONFIG(TAG, "  Device MAC: %s", format_mac(m).c_str());
  }
}

// ==================== NimBLE Sync/Reset (nimble_host.h) ====================

void ShellyBluBridge::on_nimble_synced() {
  // Log all stored bonds for diagnostics
  conn_.log_all_bonds();
  conn_.start_scan();
}

void ShellyBluBridge::on_nimble_reset(int reason) {}

int bridge_gap_event_cb(struct ble_gap_event *event, void *arg) {
  return static_cast<ShellyBluBridge *>(arg)->on_gap_event(event);
}

void ShellyBluBridge::request_connection(ShellyBluDevice *device) { conn_.request_connection(device); }
void ShellyBluBridge::disconnect() { conn_.disconnect(); }
void ShellyBluBridge::delete_bond(const uint8_t *mac) { conn_.delete_bond(mac); }

// The GATT handles of the device that is about to connect (discovery may change them later).
void ShellyBluBridge::conn_load_handles(ShellyBluDevice *device) {
  this->current_handle_data_ = device->get_handle_data();
  this->current_handle_rx_ = device->get_handle_rx();
  this->current_handle_cccd_ = device->get_handle_cccd();
  this->current_handle_tx_ = device->get_handle_tx();
}

void ShellyBluBridge::send_rpc(const std::string &method, const std::string &params, RpcCallback callback) {
  rpc_.send_rpc(method, params, std::move(callback));
}

void ShellyBluBridge::rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params,
                               RpcCallback callback) {
  rpc_.rpc_call(mac, method, params, std::move(callback));
}

void ShellyBluBridge::scan_for_devices(uint32_t duration_ms, std::function<void(const std::string &)> callback) {
  if (this->scan_report_active_.load()) {
    ESP_LOGW(TAG, "scan: one is already running");
    if (callback)
      callback("a scan is already running");
    return;
  }
  {
    LockGuard guard(this->scan_mutex_);
    this->scan_report_.start();
  }
  this->scan_report_active_.store(true);
  ESP_LOGI(TAG, "scan: listening for Shelly devices for %u s", (unsigned) (duration_ms / 1000));
  if (conn_.state == BridgeState::IDLE)
    conn_.start_scan();  // does nothing when the scan is running
  this->set_timeout("scan_for_devices", duration_ms, [this, callback]() {
    this->scan_report_active_.store(false);
    std::string full, capped;
    size_t count = 0;
    const auto model_name = [](uint16_t id) -> const char * {
      const ShellyModel *m = shelly_model_by_id(id);
      return m != nullptr ? m->name : nullptr;
    };
    const auto configured = [this](const uint8_t *mac) {
      uint8_t le[6];
      for (int i = 0; i < 6; i++)
        le[i] = mac[5 - i];
      for (auto *d : this->devices_) {
        if (d->matches_mac(le))
          return true;
      }
      return false;
    };
    {
      LockGuard guard(this->scan_mutex_);
      this->scan_report_.stop();
      count = this->scan_report_.count();
      full = this->scan_report_.format(model_name, configured);
      capped = this->scan_report_.format(model_name, configured, 255);
    }
    if (count == 0) {
      ESP_LOGI(TAG, "scan: no Shelly device heard");
      full = capped = "no Shelly device heard";
    } else {
      ESP_LOGI(TAG, "scan: %u Shelly device(s) heard", (unsigned) count);
      for (size_t pos = 0; pos < full.size();) {
        size_t end = full.find('\n', pos);
        if (end == std::string::npos)
          end = full.size();
        ESP_LOGI(TAG, "scan:   %.*s", (int) (end - pos), full.c_str() + pos);
        pos = end + 1;
      }
    }
    if (callback)
      callback(capped);
  });
}

void ShellyBluBridge::on_rpc_target_connected() { rpc_.on_target_connected(); }
void ShellyBluBridge::on_rpc_target_disconnected() { rpc_.on_target_disconnected(); }

}  // namespace esphome::shelly_blu_bridge
