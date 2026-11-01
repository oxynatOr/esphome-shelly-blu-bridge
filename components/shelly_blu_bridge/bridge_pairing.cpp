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

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// Global pairing window: one pair button for every device.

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
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::report_pairing_started (user trigger)");
  if (this->pairing_active_)
    return;
  this->pairing_active_ = true;
  this->pairing_started_cb_.call();
}

void ShellyBluBridge::report_pairing_finished(bool success) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBridge::report_pairing_finished (user trigger)");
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

}  // namespace esphome::shelly_blu_bridge
