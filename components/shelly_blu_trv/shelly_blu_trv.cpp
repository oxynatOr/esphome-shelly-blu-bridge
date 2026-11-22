#include "shelly_blu_trv.h"
#include "../shelly_blu_bridge/const.h"
#include "../shelly_blu_bridge/common_format.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

// NimBLE (only needed for start_pairing bond deletion)
#include "host/ble_store.h"

#include <cmath>
namespace esphome {
namespace shelly_blu_trv {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_trv";

// ==================== ESPHome Lifecycle ====================

void ShellyBluTrv::setup() {
  // Restore is_paired_ across reboots
  this->pref_ = global_preferences->make_preference<bool>(0xA7F14128UL ^
                    // XOR with first byte of MAC for uniqueness when multiple TRVs are used
                    ((uint32_t)this->peer_addr_[0] << 24 | (uint32_t)this->peer_addr_[1] << 16 |
                     (uint32_t)this->peer_addr_[2] << 8  | (uint32_t)this->peer_addr_[3]));
  bool saved = false;
  if (this->pref_.load(&saved)) {
    this->is_paired_ = saved;
    ESP_LOGI(TAG, "Loaded paired state: %s", this->is_paired_ ? "paired" : "not paired");
  }

  const std::string mac = format_mac(this->peer_addr_);
  ESP_LOGI(TAG, "TRV MAC: %s (paired=%s)", mac.c_str(), this->is_paired_ ? "yes" : "no");
}

void ShellyBluTrv::loop() {
  if (!this->is_paired_) return;

  uint32_t now = millis();


  // Periodic status poll
//  if (!this->initial_status_done_ || now - this->last_status_poll_ > STATUS_POLL_INTERVAL_MS) {
    if (!this->connection_active_ && (!this->initial_status_done_ || now - this->last_status_poll_ > STATUS_POLL_INTERVAL_MS)) {
    if (this->command_queue_.empty()) { // don't double-queue
      this->request_status_update();
    }
  }
}

// ==================== ShellyBluDevice interface ====================

void ShellyBluTrv::on_bthome_data(const BtHomeData &data) {
  if (!data.valid) return;

  bool changed = false;

  if (!std::isnan(data.current_temp) && data.current_temp != this->current_temp_) {
    this->current_temp_ = data.current_temp;
    changed = true;
  }
  if (!std::isnan(data.target_temp) && data.target_temp != this->target_temp_) {
    this->target_temp_ = data.target_temp;
    changed = true;
  }
  if (!std::isnan(data.battery) && data.battery != this->battery_) {
    this->battery_ = data.battery;
    changed = true;
  }

  if (changed) {
    // Bei Änderung sofort updaten und Counter zurücksetzen
    bthome_skip_counter_ = 0;
    this->update_entities_();
    ESP_LOGD(TAG, "state: bthome changed target=%.1fC current=%.1fC battery=%.0f%%",
             this->target_temp_, this->current_temp_, this->battery_);
  } else {
    // Keine Änderung – Counter erhöhen
    this->bthome_skip_counter_++;
    if (this->bthome_skip_counter_ >= this->bthome_fore_update_count) {
      this->bthome_skip_counter_ = 0;
      this->update_entities_();  // Erzwungenes Update (z. B. für last_seen)
      ESP_LOGD(TAG, "state: bthome forced_update target=%.1fC current=%.1fC battery=%.0f%%",
               this->target_temp_, this->current_temp_, this->battery_);
    } else {
      ESP_LOGD(TAG, "BTHome: No change, skip (%d/%d)", this->bthome_skip_counter_,this->bthome_fore_update_count );
    }
  }
}

void ShellyBluTrv::on_connected() {
  if (!this->is_paired_) {
    // Pairing sequence: GetConfig → GetStatus → GetDeviceInfo → TRV.PairingComplete
    ESP_LOGI(TAG, "Starting pairing sequence...");
    this->bridge_->send_rpc("Shelly.GetConfig", "", [this](bool ok, const std::string &json) {
      this->on_get_config_(ok, json);
      if (!ok) {
        ESP_LOGW(TAG, "Pairing: GetConfig failed");
        this->bridge_->disconnect();
        return;
      }
      this->bridge_->send_rpc("Shelly.GetStatus", "", [this](bool ok, const std::string &json) {
        this->on_get_status_(ok, json);
        if (!ok) {
          ESP_LOGW(TAG, "Pairing: GetStatus failed");
          this->bridge_->disconnect();
          return;
        }
        this->bridge_->send_rpc("Shelly.GetDeviceInfo", "",
            [this](bool ok, const std::string &json) { this->on_get_device_info_(ok, json); });
      });
    });
  } else {
    // Already paired — process queued commands
    this->process_queue_();
    this->connection_active_ = true;
  }
}

void ShellyBluTrv::on_disconnected() {
  // for notfy we need to set false
  this->connection_active_ = false;
}

void ShellyBluTrv::disconnect_if_idle_() {
  if (!this->is_paired_) return;  // Während Pairing nicht trennen
  if (this->bridge_) {
    ESP_LOGD(TAG, "Disconnecting after operation (queue size = %d)", (int)command_queue_.size());
    this->set_timeout(100, [this]() {
      if (this->bridge_) {
        this->bridge_->disconnect();
      }
    });
  }
}
// ==================== Actions ====================

void ShellyBluTrv::set_target_temperature(float temp_c) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"target_C\":%.1f}", temp_c);
  this->queue_command_("TRV.SetTarget", params, [this](bool ok, const std::string &json) {
    if (ok) {
      ESP_LOGI(TAG, "Target temperature set");
      this->refresh_remote_state_();
    }
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_boost(uint16_t duration_s) {
  std::string params = (duration_s > 0)
      ? shelly_blu_bridge::str_sprintf("{\"id\":0,\"duration\":%u}", duration_s)
      : std::string("{\"id\":0}");
  this->queue_command_("TRV.SetBoost", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::clear_boost() {
  this->queue_command_("TRV.ClearBoost", "{\"id\":0}", [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_override(float temp_c, uint16_t duration_s) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"target_C\":%.1f,\"duration\":%u}", temp_c, duration_s);
  this->queue_command_("TRV.SetOverride", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::clear_override() {
  this->queue_command_("TRV.ClearOverride", "{\"id\":0}", [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::calibrate() {
  this->queue_command_("TRV.Calibrate", "{\"id\":0}", [this](bool ok, const std::string &json) {
    if (ok) {
      ESP_LOGI(TAG, "Calibration command sent to TRV");
      this->refresh_remote_state_();
    }
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_flag(const std::string &flag) {
  std::string params = "{\"id\":0,\"flag\":\"" + flag + "\"}";
  this->queue_command_("TRV.SetFlag", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::clear_flag(const std::string &flag) {
  std::string params = "{\"id\":0,\"flag\":\"" + flag + "\"}";
  this->queue_command_("TRV.ClearFlag", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_valve_position(uint8_t percent) {
  if (percent > 100) percent = 100;
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"pos\":%u}", percent);
  this->queue_command_("TRV.SetPosition", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_min_valve_position(uint8_t percent) {
  if (percent > 100) percent = 100;
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"config\":{\"min_valve_position\":%u}}", percent);
  this->queue_command_("Trv.SetConfig", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::reboot() {
  this->queue_command_("Shelly.Reboot", "{\"id\":0}", [this](bool ok, const std::string &json) {
    ESP_LOGI(TAG, "Reboot %s", ok ? "sent" : "failed");
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::factory_reset() {
  this->queue_command_("Shelly.FactoryReset", "{\"id\":0}", [this](bool ok, const std::string &json) {
    ESP_LOGW(TAG, "FactoryReset %s", ok ? "sent" : "failed");
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::show_message(const std::string &msg) {
  std::string m = msg.size() > 10 ? msg.substr(0, 10) : msg;
  std::string params = "{\"id\":0,\"message\":\"" + m + "\"}";
  this->queue_command_("Trv.ShowMessage", params, [this](bool ok, const std::string &json) {
    ESP_LOGD(TAG, "ShowMessage %s", ok ? "sent" : "failed");
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_enable(bool enable) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"config\":{\"enable\":%s}}", enable ? "true" : "false");
  this->queue_command_("Trv.SetConfig", params, [this](bool ok, const std::string &json) {
    if (ok) this->refresh_remote_state_();
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_external_temperature(float temp_c) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"t_C\":%.2f}", temp_c);
  this->queue_command_("TRV.SetExternalTemperature", params, [this](bool ok, const std::string &json) {
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::request_status_update() {
  this->queue_command_("Shelly.GetStatus", "",
      [this](bool ok, const std::string &json) { this->on_get_status_(ok, json); });
  //this->disconnect_if_idle_();
}

void ShellyBluTrv::start_pairing() {
  ESP_LOGI(TAG, "announce: pairing: requested mode=trv");
  ESP_LOGW(TAG, "announce: action_required: press_sync_button_on_trv");

  this->is_paired_         = false;
  this->pairing_requested_ = true;
  this->save_paired_();

  // If currently connected, delete bond after disconnect (can't delete during SMP)
  if (this->bridge_ && this->bridge_->get_conn_handle() != 0xFFFF &&
      this->bridge_->get_state() != BridgeState::IDLE) {
    ESP_LOGW(TAG, "state: connection_active=true bond_delete_on_disconnect=true");
    this->bridge_->request_bond_delete_on_disconnect();
    this->bridge_->disconnect();
  } else if (this->bridge_) {
    this->bridge_->delete_bond(this->peer_addr_);
  }
}

// ==================== Command Queue ====================

void ShellyBluTrv::queue_command_(const std::string &method, const std::string &params,
                                   RpcCallback callback) {
  QueuedCommand cmd;
  cmd.method   = method;
  cmd.params   = params;
  cmd.callback = callback;
  this->command_queue_.push_back(cmd);

  if (this->bridge_)
    this->bridge_->request_connection(this);
}

void ShellyBluTrv::process_queue_() {
  if (this->command_queue_.empty()) { 
    this->disconnect_if_idle_();
    return;
  }
  if (!this->bridge_ || this->bridge_->get_conn_handle() == 0xFFFF) return;

  auto cmd = this->command_queue_.front();
  this->command_queue_.pop_front();

  ESP_LOGD(TAG, "Sending queued command: %s", cmd.method.c_str());
  this->bridge_->send_rpc(cmd.method, cmd.params, cmd.callback);
}

void ShellyBluTrv::refresh_remote_state_() {
  this->bridge_->send_rpc("Shelly.GetConfig", "", [this](bool ok, const std::string &json) {
    this->on_get_config_(ok, json);
    if (!ok) return;
    this->bridge_->send_rpc("Shelly.GetStatus", "", [this](bool ok2, const std::string &json2) {
      this->on_get_status_(ok2, json2);
      if (!ok2) return;
      this->bridge_->send_rpc("Shelly.GetDeviceInfo", "",
          [this](bool ok3, const std::string &json3) { this->on_get_device_info_(ok3, json3); });
    });
  });
}

// ==================== Preferences ====================

void ShellyBluTrv::save_paired_() {
  this->pref_.save(&this->is_paired_);
}

// ==================== RPC Response Handlers ====================

void ShellyBluTrv::on_get_status_(bool success, const std::string &json) {
  if (!success) { 
    ESP_LOGW(TAG, "GetStatus failed"); 
    this->disconnect_if_idle_(); 
    return; 
  }

  float current = json_extract_float_(json, "\"current_C\":");
  float target  = json_extract_float_(json, "\"target_C\":");
  int   pos     = json_extract_int_(json,   "\"pos\":");
  float tC      = json_extract_float_(json, "\"tC\":");

  if (!std::isnan(current)) this->current_temp_ = current;
  if (!std::isnan(target))  this->target_temp_  = target;
  if (!std::isnan(tC) && std::isnan(this->current_temp_)) this->current_temp_ = tC;
  if (pos >= 0) this->valve_pos_ = pos;

  this->initial_status_done_ = true;
  this->last_status_poll_    = millis();
  this->update_entities_();

  ESP_LOGD(TAG, "state: trv current=%.1fC target=%.1fC valve=%d%%",
           this->current_temp_, this->target_temp_, this->valve_pos_);
  this->disconnect_if_idle_();           
}

void ShellyBluTrv::on_get_config_(bool success, const std::string &json) {
  if (!success) return;
  if (json_contains_(json, "\"enable\":false")) this->enabled_ = false;
  else if (json_contains_(json, "\"enable\":true")) this->enabled_ = true;
  this->update_entities_();
  this->disconnect_if_idle_();
}

void ShellyBluTrv::on_get_device_info_(bool success, const std::string &json) {
  if (!success) {
    ESP_LOGW(TAG, "GetDeviceInfo failed");
    if (!this->is_paired_) this->bridge_->disconnect();
    return;
  }
  this->device_id_          = json_extract_string_(json, "\"id\":\"");
  this->firmware_version_   = json_extract_string_(json, "\"fw_id\":\"");
  ESP_LOGI(TAG, "TRV Device: %s  FW: %s", device_id_.c_str(), firmware_version_.c_str());

  if (!this->is_paired_) {
    this->bridge_->send_rpc("TRV.PairingComplete", "{\"id\":0,\"success\":true}",
        [this](bool ok, const std::string &json) { this->on_pairing_complete_(ok, json); });
  }
  this->disconnect_if_idle_();
}

void ShellyBluTrv::on_pairing_complete_(bool success, const std::string &json) {
  if (success) {
    ESP_LOGI(TAG, "announce: pairing: success mode=trv bonded=true");
    this->is_paired_         = true;
    this->pairing_requested_ = false;
    this->save_paired_();
  } else {
    ESP_LOGW(TAG, "PairingComplete failed!");
    this->bridge_->disconnect();
  }
  this->disconnect_if_idle_();
}

// ==================== JSON Helpers ====================

float ShellyBluTrv::json_extract_float_(const std::string &json, const std::string &key) {
  size_t pos = json.find(key);
  if (pos == std::string::npos) return NAN;
  return strtof(json.c_str() + pos + key.size(), nullptr);
}

int ShellyBluTrv::json_extract_int_(const std::string &json, const std::string &key) {
  size_t pos = json.find(key);
  if (pos == std::string::npos) return -1;
  return atoi(json.c_str() + pos + key.size());
}

std::string ShellyBluTrv::json_extract_string_(const std::string &json, const std::string &key) {
  size_t pos = json.find(key);
  if (pos == std::string::npos) return "";
  pos += key.size();
  size_t end = json.find('"', pos);
  if (end == std::string::npos) return "";
  return json.substr(pos, end - pos);
}

bool ShellyBluTrv::json_contains_(const std::string &json, const std::string &key) {
  return json.find(key) != std::string::npos;
}

// ==================== Entity Updates ====================

void ShellyBluTrv::update_entities_() {
  if (this->climate_) {
    auto *c = this->climate_;
    if (!std::isnan(this->current_temp_)) c->current_temperature = this->current_temp_;
    if (!std::isnan(this->target_temp_))  c->target_temperature  = this->target_temp_;
    c->mode = this->enabled_ ? climate::CLIMATE_MODE_HEAT : climate::CLIMATE_MODE_OFF;
    c->publish_state();
  }
  if (this->battery_sensor_ && !std::isnan(this->battery_))
    this->battery_sensor_->publish_state(this->battery_);
  if (this->valve_sensor_)
    this->valve_sensor_->publish_state(this->valve_pos_);
  if (this->temperature_sensor_ && !std::isnan(this->current_temp_))
    this->temperature_sensor_->publish_state(this->current_temp_);
  this->state_callbacks_.call();
}


}  // namespace shelly_blu_trv
}  // namespace esphome
