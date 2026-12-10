#include "pairing_coordinator.h"
#include "const.h"
#include "common_format.h"
#include "thread_check.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstring>

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

const ShellyModel *shelly_model_by_id(uint16_t id) {
  for (const auto &m : SHELLY_MODELS) {
    if (m.id == id)
      return &m;
  }
  return nullptr;
}

void PairingCoordinator::publish_status_(const char *status) {
  if (this->status_sensor_ != nullptr)
    this->status_sensor_->publish_state(status);
}

bool PairingCoordinator::open_window() {
  if (this->window_open_) {
    ESP_LOGW(TAG, "pair: already waiting for a device");
    return false;
  }
  this->window_open_ = true;
  this->window_until_ms_ = millis() + GLOBAL_PAIR_WINDOW_MS;
  this->unknown_reported_.clear();

  ESP_LOGW(TAG, "%s", "==================================================");
  ESP_LOGE(TAG, "   >>>  PUT A DEVICE INTO PAIRING MODE NOW  <<<");
  ESP_LOGW(TAG, "   hold its button (or press it several times, as its docs say) until it enters pairing mode");
  ESP_LOGW(TAG, "   the bridge works out which device it is and pairs it");
  ESP_LOGW(TAG, "   %us left", (unsigned) (GLOBAL_PAIR_WINDOW_MS / 1000));
  ESP_LOGW(TAG, "%s", "==================================================");
  this->publish_status_("Waiting for a device");
  return true;
}

void PairingCoordinator::report_started() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::report_pairing_started (user trigger)");
  if (this->active_)
    return;
  this->active_ = true;
  this->started_cb_.call();
}

void PairingCoordinator::report_finished(bool success) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::report_pairing_finished (user trigger)");
  // Deliberately fires for every device, not only the ones the global button started: a
  // single place to hang a notification on is the point, and it saves tracking who was up.
  this->active_ = false;
  this->finished_cb_.call(success);
}

void PairingCoordinator::close_window_(const char *status) {
  this->window_open_ = false;
  this->window_until_ms_ = 0;
  this->unknown_reported_.clear();
  this->publish_status_(status);
}

void PairingCoordinator::claim(ShellyBluDevice *device, uint16_t model_id) {
  // First device to raise the flag wins; later ones in the same window are ignored.
  if (!this->window_open_.load())
    return;
  portENTER_CRITICAL(&this->unknown_mux_);
  if (this->pending_device_ == nullptr) {
    this->pending_model_ = model_id;
    this->pending_device_ = device;
  }
  portEXIT_CRITICAL(&this->unknown_mux_);
}

// NimBLE task: only queue. The "already named" list is the loop's, so nothing here touches it.
void PairingCoordinator::report_unknown_device(const uint8_t *addr, uint16_t model_id) {
  UnknownDevice entry;
  memcpy(entry.addr, addr, 6);
  entry.model_id = model_id;
  portENTER_CRITICAL(&this->unknown_mux_);
  if (this->unknown_queue_.size() < UNKNOWN_QUEUE_MAX)
    this->unknown_queue_.push_back(entry);
  portEXIT_CRITICAL(&this->unknown_mux_);
}

void PairingCoordinator::drain_unknown_queue_() {
  while (true) {
    UnknownDevice entry;
    portENTER_CRITICAL(&this->unknown_mux_);
    if (this->unknown_queue_.empty()) {
      portEXIT_CRITICAL(&this->unknown_mux_);
      return;
    }
    entry = this->unknown_queue_.front();
    this->unknown_queue_.pop_front();
    portEXIT_CRITICAL(&this->unknown_mux_);

    bool already_named = false;
    for (const auto &seen : this->unknown_reported_) {
      if (memcmp(seen.addr, entry.addr, 6) == 0) {
        already_named = true;
        break;
      }
    }
    if (already_named)
      continue;
    this->unknown_reported_.push_back(entry);

    const ShellyModel *model = shelly_model_by_id(entry.model_id);
    // Reported, never paired. There is no key of ours to push — the device generates its
    // own after the passkey write and we only read it back — and without a YAML entry
    // there would be no component to store it in and no entities for its values.
    ESP_LOGW(TAG, "%s", "==================================================");
    ESP_LOGE(TAG, "   ***  UNKNOWN DEVICE IN PAIRING MODE  ***");
    if (model != nullptr) {
      ESP_LOGW(TAG, "   %s — %s (%s)", format_mac(entry.addr).c_str(), model->sku, model->name);
    } else {
      ESP_LOGW(TAG, "   %s — unknown model id 0x%04X", format_mac(entry.addr).c_str(), entry.model_id);
    }
    ESP_LOGW(TAG, "   not configured in this YAML — add it, then pair again");
    ESP_LOGW(TAG, "%s", "==================================================");
    this->publish_status_(model != nullptr ? model->sku : "Unknown device");
  }
}

// Global pairing runs here, not in the GAP callback that spotted the device: the match
// happens on the NimBLE task and start_provisioning() belongs on the ESPHome thread.
void PairingCoordinator::run() {
  this->drain_unknown_queue_();
  ShellyBluDevice *device = nullptr;
  uint16_t model_id = 0;
  portENTER_CRITICAL(&this->unknown_mux_);
  device = this->pending_device_;
  model_id = this->pending_model_;
  this->pending_device_ = nullptr;
  portEXIT_CRITICAL(&this->unknown_mux_);
  if (device != nullptr) {
    const ShellyModel *model = shelly_model_by_id(model_id);
    ESP_LOGI(TAG, "pair: %s is in pairing mode%s%s", format_mac(device->get_mac()).c_str(),
             model != nullptr ? " — " : "", model != nullptr ? model->sku : "");
    this->close_window_(model != nullptr ? model->sku : "Pairing");
    device->start_provisioning();
  }
  if (this->window_open_ && (int32_t) (millis() - this->window_until_ms_) >= 0) {
    ESP_LOGW(TAG, "%s", "==================================================");
    ESP_LOGE(TAG, "   ***  NOTHING ENTERED PAIRING MODE  ***");
    ESP_LOGW(TAG, "   no device advertised pairing mode within %us", (unsigned) (GLOBAL_PAIR_WINDOW_MS / 1000));
    // Not every model raises the flag: it is confirmed on the Button1, the Door/Window, the
    // RC Button 4 and the Wall Switch 4, never observed on the Remote Control ZB, and untested elsewhere.
    ESP_LOGW(TAG, "   some models never advertise it — use that device's own");
    ESP_LOGW(TAG, "   provisioning button instead");
    ESP_LOGW(TAG, "%s", "==================================================");
    this->close_window_("Nothing entered pairing mode");
    // No device was ever involved, so nothing else can report this one.
    this->report_finished(false);
  }
}

}  // namespace esphome::shelly_blu_bridge
