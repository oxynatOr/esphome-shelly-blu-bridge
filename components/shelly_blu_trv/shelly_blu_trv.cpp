#include "shelly_blu_trv.h"
#include "../shelly_blu_bridge/const.h"
#include "../shelly_blu_bridge/common_format.h"
#include "../shelly_blu_bridge/rpc_frame.h"
#include "../shelly_blu_bridge/shelly_blu_uuids.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

// NimBLE (only needed for start_pairing bond deletion)
#include "host/ble_store.h"

#include <cmath>
namespace esphome {
namespace shelly_blu_trv {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_trv";

// Commands wait until the TRV is heard. It sends every 8 to 9 s, so after this long something is wrong.
static constexpr uint32_t COMMAND_WAIT_WARN_MS = 60000;

// ==================== ESPHome Lifecycle ====================

void ShellyBluTrv::setup() {
  // Restore is_paired_ across reboots
  this->pref_ = global_preferences->make_preference<bool>(0xA7F14128UL ^
                    // XOR with four bytes of the address (little endian: its low part) so several TRVs do not share one slot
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

  if (this->command_queue_.empty() || this->connection_active_) {
    this->waiting_since_ms_ = now;
    this->waiting_reported_ = false;
  } else if (!this->waiting_reported_ && now - this->waiting_since_ms_ > COMMAND_WAIT_WARN_MS) {
    this->waiting_reported_ = true;
    ESP_LOGW(TAG, "%u command(s) waiting for %u s: no connection to the TRV yet. Is it in range, are its batteries ok?",
             (unsigned) this->command_queue_.size(), (unsigned) (COMMAND_WAIT_WARN_MS / 1000));
  }

  // Periodic status poll, more often while the TRV reports an error (the errors are only in the status)
  const uint32_t interval =
      trv_poll_interval_ms(this->errors_.any(), this->status_interval_ms_, this->problem_status_interval_ms_);
  // The settings entities need their values once: read them after the first status, again every 5 min if that failed.
  if (this->initial_status_done_ && !this->settings_read_ && !this->connection_active_ && this->has_settings_() &&
      this->command_queue_.empty() && (!this->settings_try_made_ || now - this->last_settings_try_ms_ > 300000)) {
    this->settings_try_made_ = true;
    this->last_settings_try_ms_ = now;
    this->queue_action_([this]() { this->read_settings_step_(0); });
  }

  if (!this->connection_active_ &&
      trv_status_poll_due(now, interval, this->initial_status_done_, this->last_status_poll_, this->status_failed_,
                          this->status_failed_at_)) {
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
  this->defer([this]() { this->handle_connected_(); });
}

void ShellyBluTrv::on_disconnected() {
  this->defer([this]() { this->handle_disconnected_(); });
}

bool ShellyBluTrv::link_is_ours_() const {
  return this->bridge_ != nullptr && this->bridge_->get_conn_handle() != 0xFFFF &&
         this->bridge_->conn().active_device == this;
}

void ShellyBluTrv::disconnect_own_link_() {
  if (this->link_is_ours_())
    this->bridge_->disconnect();
}

void ShellyBluTrv::handle_connected_() {
  // The link may be gone again by now.
  if (!this->link_is_ours_() || this->bridge_->get_state() != BridgeState::CONNECTED)
    return;
  if (!this->is_paired_ && !this->pairing_requested_) {
    // The connection was requested before the pairing window closed.
    ESP_LOGD(TAG, "state: connected without a pairing run, disconnecting");
    this->disconnect_own_link_();
    return;
  }
  this->connection_active_ = true;
  this->link_done_ = false;
  if (!this->is_paired_) {
    // Pairing sequence: GetConfig → GetStatus → GetDeviceInfo → TRV.PairingComplete
    ESP_LOGI(TAG, "Starting pairing sequence...");
    this->bridge_->send_rpc("Shelly.GetConfig", "", [this](bool ok, const std::string &json) {
      this->on_get_config_(ok, json);
      if (!ok) {
        ESP_LOGW(TAG, "Pairing: GetConfig failed");
        this->disconnect_own_link_();
        return;
      }
      this->bridge_->send_rpc("Shelly.GetStatus", "", [this](bool ok, const std::string &json) {
        this->on_get_status_(ok, json);
        if (!ok) {
          ESP_LOGW(TAG, "Pairing: GetStatus failed");
          this->disconnect_own_link_();
          return;
        }
        this->bridge_->send_rpc("Shelly.GetDeviceInfo", "",
            [this](bool ok, const std::string &json) { this->on_get_device_info_(ok, json); });
      });
    });
  } else {
    // Already paired — process queued commands
    this->process_queue_();
  }
}

void ShellyBluTrv::handle_disconnected_() {
  this->refreshing_ = false;
  this->connection_active_ = false;
  this->cancel_timeout("trv_go_on");
}

// An operation is over: send what is waiting on the same connection, or disconnect. After a short pause, so a command
// that comes right behind still gets this connection. The timer has a name: two calls must not send two commands.
void ShellyBluTrv::disconnect_if_idle_() {
  if (!this->is_paired_) return;  // Während Pairing nicht trennen
  if (this->refreshing_) return;    // the refresh chain disconnects at its end
  if (this->bridge_)
    this->set_timeout("trv_go_on", 100, [this]() { this->go_on_(); });
}

void ShellyBluTrv::go_on_() {
  // Gone meanwhile: the open connection may be another device's.
  if (!this->connection_active_ || !this->link_is_ours_()) return;
  switch (trv_next_step(!this->command_queue_.empty(), this->refresh_due_, this->link_done_)) {
    case TrvNextStep::SEND:
      this->process_queue_();
      break;
    case TrvNextStep::REFRESH:
      this->refresh_remote_state_();
      break;
    case TrvNextStep::DISCONNECT:
      ESP_LOGD(TAG, "Disconnecting after operation (queue size = %d)", (int) this->command_queue_.size());
      this->disconnect_own_link_();
      break;
  }
}

// ==================== Actions ====================

void ShellyBluTrv::set_target_temperature(float temp_c) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"target_C\":%.1f}", temp_c);
  this->queue_command_("TRV.SetTarget", params, [this](bool ok, const std::string &json) {
    if (ok) {
      ESP_LOGI(TAG, "Target temperature set");
      this->refresh_remote_state_();
    } else {
      this->disconnect_if_idle_();
    }
  });
}

void ShellyBluTrv::set_boost(uint16_t duration_s) {
  std::string params = (duration_s > 0)
      ? shelly_blu_bridge::str_sprintf("{\"id\":0,\"duration\":%u}", duration_s)
      : std::string("{\"id\":0}");
  this->queue_command_("TRV.SetBoost", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::clear_boost() {
  this->queue_command_("TRV.ClearBoost", "{\"id\":0}", [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_override(float temp_c, uint16_t duration_s) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"target_C\":%.1f,\"duration\":%u}", temp_c, duration_s);
  this->queue_command_("TRV.SetOverride", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::clear_override() {
  this->queue_command_("TRV.ClearOverride", "{\"id\":0}", [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::calibrate() {
  // The calibration takes up to 10 s, and the TRV answers nothing else meanwhile: the status is read afterwards.
  this->queue_command_("TRV.Calibrate", "{\"id\":0}", [this](bool ok, const std::string &json) {
    if (ok) {
      ESP_LOGI(TAG, "Calibration started, the status follows in 15 s");
      this->set_timeout("trv_after_calibrate", 15000, [this]() { this->request_status_update(); });
    } else {
      ESP_LOGW(TAG, "Calibration command failed");
    }
    this->link_done_ = true;
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_flag(const std::string &flag) {
  std::string params = "{\"id\":0,\"flag\":\"" + json_escape(flag) + "\"}";
  this->queue_command_("TRV.SetFlag", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::clear_flag(const std::string &flag) {
  std::string params = "{\"id\":0,\"flag\":\"" + json_escape(flag) + "\"}";
  this->queue_command_("TRV.ClearFlag", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_valve_position(uint8_t percent) {
  if (percent > 100) percent = 100;
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"pos\":%u}", percent);
  this->queue_command_("TRV.SetPosition", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_min_valve_position(uint8_t percent) {
  if (percent > 100) percent = 100;
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"config\":{\"min_valve_position\":%u}}", percent);
  this->queue_command_("Trv.SetConfig", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

// ==================== Settings ====================

bool ShellyBluTrv::has_settings_() const {
  for (const auto &s : this->settings_)
    if (s.num != nullptr || s.sw != nullptr || s.sel != nullptr || s.txt != nullptr)
      return true;
  return false;
}

void ShellyBluTrv::write_setting(uint8_t idx, double value, const std::string &text) {
  if (idx >= SETTING_COUNT) return;
  const SettingDef &def = SETTINGS[idx];
  ESP_LOGI(TAG, "setting: writing %s", def.conf);
  this->queue_command_(setting_write_method(def), setting_params(def, value, text),
                       [this, idx](bool ok, const std::string &json) {
                         if (ok) {
                           ESP_LOGI(TAG, "setting: %s written, reading the settings back", SETTINGS[idx].conf);
                           this->read_settings_step_(0);  // ends with the disconnect
                         } else {
                           ESP_LOGW(TAG, "setting: the TRV refused %s", SETTINGS[idx].conf);
                           this->disconnect_if_idle_();
                         }
                       });
}

// Whether any entity lives in the part of the config that the read step asks for.
bool ShellyBluTrv::settings_step_used_(uint8_t step) const {
  for (uint8_t i = 0; i < SETTING_COUNT; i++) {
    const auto &s = this->settings_[i];
    if ((s.num != nullptr || s.sw != nullptr || s.sel != nullptr || s.txt != nullptr) &&
        setting_read_step(SETTINGS[i]) == step)
      return true;
  }
  return false;
}

// Trv.GetConfig, Temperature.GetConfig and Sys.GetConfig one after the other on the open connection (only those that an
// entity needs). Like refresh_remote_state_(), the chain disconnects once at its end.
void ShellyBluTrv::read_settings_step_(uint8_t step) {
  while (step < 3 && !this->settings_step_used_(step))
    step++;
  if (step >= 3) {
    this->finish_refresh_();
    return;
  }
  this->refreshing_ = true;
  this->bridge_->send_rpc(setting_read_method(step), "{\"id\":0}", [this, step](bool ok, const std::string &json) {
    if (!ok) {
      ESP_LOGW(TAG, "settings: %s failed", setting_read_method(step));
      this->link_done_ = true;
      this->finish_refresh_();
      return;
    }
    this->settings_read_ = true;
    this->apply_settings_(json);
    this->read_settings_step_(step + 1);
  });
}

void ShellyBluTrv::apply_settings_(const std::string &json) {
  for (uint8_t i = 0; i < SETTING_COUNT; i++) {
    const auto &s = this->settings_[i];
    if (s.num == nullptr && s.sw == nullptr && s.sel == nullptr && s.txt == nullptr)
      continue;
    const SettingValue v = parse_setting(SETTINGS[i], json);
    if (!v.found)
      continue;
    if (s.num != nullptr && !std::isnan(v.value))
      s.num->publish_state(static_cast<float>(v.value));
    if (s.sw != nullptr)
      s.sw->publish_state(v.value != 0);
    if (s.sel != nullptr && s.sel->has_option(v.text))
      s.sel->publish_state(v.text);
    if (s.txt != nullptr)
      s.txt->publish_state(v.text);
  }
}

void ShellyBluTrv::reboot() {
  this->queue_command_("Shelly.Reboot", "{\"id\":0}", [this](bool ok, const std::string &json) {
    ESP_LOGI(TAG, "Reboot %s", ok ? "sent" : "failed");
    this->link_done_ = true;
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::factory_reset() {
  this->queue_command_("Shelly.FactoryReset", "{\"id\":0}", [this](bool ok, const std::string &json) {
    ESP_LOGW(TAG, "FactoryReset %s", ok ? "sent" : "failed");
    this->link_done_ = true;
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::show_message(const std::string &msg) {
  // The display takes 4 characters: cut at 4 bytes, but never inside a UTF-8 sequence.
  size_t n = msg.size() > 4 ? 4 : msg.size();
  while (n > 0 && n < msg.size() && (static_cast<uint8_t>(msg[n]) & 0xC0) == 0x80)
    n--;
  std::string params = "{\"id\":0,\"message\":\"" + json_escape(msg.substr(0, n)) + "\"}";
  this->queue_command_("Trv.ShowMessage", params, [this](bool ok, const std::string &json) {
    ESP_LOGD(TAG, "ShowMessage %s", ok ? "sent" : "failed");
    this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_enable(bool enable) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"config\":{\"enable\":%s}}", enable ? "true" : "false");
  this->queue_command_("Trv.SetConfig", params, [this](bool ok, const std::string &json) {
    if (ok)
      this->refresh_remote_state_();  // ends with the disconnect
    else
      this->disconnect_if_idle_();
  });
}

void ShellyBluTrv::set_external_temperature(float temp_c) {
  std::string params = shelly_blu_bridge::str_sprintf("{\"id\":0,\"t_C\":%.2f}", temp_c);
  this->queue_command_("TRV.SetExternalTemperature", params, [this](bool ok, const std::string &json) {
    this->disconnect_if_idle_();
  });
}

// The TRV's clock restarts at 00:00 with every restart of the TRV. Set once after the bridge started, then daily.
void ShellyBluTrv::maybe_sync_time_() {
  if (this->time_ == nullptr || !this->is_paired_)
    return;
  const uint32_t now = millis();
  if (this->time_synced_ && now - this->last_time_sync_ms_ < 24UL * 3600UL * 1000UL)
    return;
  this->sync_time();
}

void ShellyBluTrv::sync_time() {
  if (this->time_ == nullptr) {
    ESP_LOGW(TAG, "time sync: no time_id in the YAML");
    return;
  }
  if (!this->time_->now().is_valid()) {
    ESP_LOGW(TAG, "time sync: the time is not known yet");
    return;
  }
  QueuedCommand cmd;
  cmd.method = "Sys.SetTime";
  // Taken when the command is sent, not now: it waits until the TRV is heard, and the clock would be late by that.
  cmd.make_params = [this]() {
    const ESPTime local = this->time_->now();
    const ESPTime utc = ESPTime::from_epoch_utc(local.timestamp);
    const int offset = utc_offset_seconds(local.hour * 3600 + local.minute * 60 + local.second,
                                          utc.hour * 3600 + utc.minute * 60 + utc.second);
    const uint32_t unixtime = static_cast<uint32_t>(local.timestamp);
    ESP_LOGD(TAG, "time sync: sending unixtime=%u offset=%d s", (unsigned) unixtime, offset);
    return set_time_params(unixtime, offset);
  };
  cmd.callback = [this](bool ok, const std::string &json) {
    if (ok) {
      ESP_LOGI(TAG, "time sync: the TRV's clock is set");
      this->time_synced_ = true;
      this->last_time_sync_ms_ = millis();
    } else {
      ESP_LOGW(TAG, "time sync: the TRV refused the time");
    }
    this->disconnect_if_idle_();
  };
  this->push_command_(std::move(cmd));
}

void ShellyBluTrv::probe_encryption() {
  if (!this->is_paired_) {
    ESP_LOGW(TAG, "probe: pair the TRV first, the characteristic can only be read on a bonded link");
    return;
  }
  this->queue_action_([this]() {
    ESP_LOGI(TAG, "probe: asking for the encryption key characteristic");
    this->bridge_->gatt_read_char(UUID_ENC_KEY_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
      // From the NimBLE task: the rest runs in the main loop. A value of 16 bytes would be a key and is never shown;
      // any other length cannot be one, and its bytes say what the characteristic is.
      const std::string value = (ok && data != nullptr && len != 16) ? hex_string(data, len) : std::string();
      this->defer([this, ok, len, value]() {
        if (!ok) {
          ESP_LOGI(TAG, "probe: no readable encryption key characteristic: the TRV most likely sends BTHome "
                        "unencrypted only");
        } else if (len == 16) {
          ESP_LOGI(TAG, "probe: the TRV has the encryption key characteristic (16 bytes read, not shown): the way "
                        "the other BLU devices switch on encrypted BTHome may work here");
        } else {
          ESP_LOGI(TAG, "probe: a characteristic with the key's UUID exists, but it holds %u byte(s) (%s), not the 16 "
                        "of a key: no key is set, the TRV probably sends BTHome unencrypted only",
                   (unsigned) len, value.c_str());
        }
        this->process_queue_();
      });
    });
  });
}

// ==================== Passkey (PIN) ====================

void ShellyBluTrv::write_passkey() {
  if (!this->is_paired_) {
    ESP_LOGW(TAG, "passkey: pair the TRV first, the passkey can only be written on a bonded link");
    return;
  }
  if (this->passkey_ == 0) {
    ESP_LOGW(TAG, "passkey: no passkey in the YAML");
    return;
  }
  this->write_passkey_(false);
}

// Reads the key characteristic; writes the passkey if there is no key yet. Only the key's length is ever logged.
void ShellyBluTrv::write_passkey_(bool verify_only) {
  this->queue_action_([this, verify_only]() {
    this->bridge_->gatt_read_char(UUID_ENC_KEY_LE, [this, verify_only](bool ok, const uint8_t *data, uint16_t len) {
      // From the NimBLE task: the rest runs in the main loop.
      bool has_key = false;
      for (uint16_t i = 0; ok && data != nullptr && len == 16 && i < len; i++)
        has_key = has_key || data[i] != 0;
      this->defer([this, verify_only, ok, len, has_key]() {
        if (!ok) {
          ESP_LOGW(TAG, "passkey: the key characteristic could not be read, nothing written");
        } else if (has_key) {
          ESP_LOGI(TAG, "passkey: the TRV has a 16-byte key: encryption is on%s",
                   verify_only ? "" : " already, nothing written");
        } else if (verify_only) {
          ESP_LOGI(TAG, "passkey: no encryption key (%u byte(s)): the advertisements stay unencrypted", (unsigned) len);
          this->check_passkey_stored_();  // goes on with the queue itself
          return;
        } else {
          const uint32_t key = this->passkey_;
          const uint8_t value[4] = {(uint8_t) key, (uint8_t) (key >> 8), (uint8_t) (key >> 16), (uint8_t) (key >> 24)};
          ESP_LOGI(TAG, "passkey: writing the passkey to the TRV, checking for the key in 10 s");
          // Scheduled before the write: the TRV may restart on it, and then no answer comes.
          this->set_timeout("trv_passkey_verify", 10000, [this]() { this->write_passkey_(true); });
          this->bridge_->gatt_write_char(UUID_PASSKEY_LE, value, sizeof(value), [this](bool written) {
            this->defer([this, written]() {
              ESP_LOGI(TAG, "passkey: write %s", written ? "acknowledged" : "not acknowledged");
              this->process_queue_();
            });
          });
          return;
        }
        this->process_queue_();
      });
    });
  });
}

// Whether the TRV kept what was written. Only the outcome of the comparison is logged, never a value.
void ShellyBluTrv::check_passkey_stored_() {
  this->bridge_->gatt_read_char(UUID_PASSKEY_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
    uint32_t stored = 0;
    for (uint16_t i = 0; ok && data != nullptr && i < len && i < 4; i++)
      stored |= (uint32_t) data[i] << (8 * i);
    const bool same = ok && len == 4 && stored == this->passkey_;
    const bool zero = stored == 0;
    this->defer([this, ok, len, same, zero]() {
      if (!ok) {
        ESP_LOGI(TAG, "passkey: the passkey characteristic cannot be read back");
      } else {
        ESP_LOGI(TAG, "passkey: read back %u byte(s): %s", (unsigned) len,
                 same ? "the passkey of the YAML" : zero ? "zero, the TRV did not keep it" : "a different value");
      }
      this->process_queue_();
    });
  });
}

void ShellyBluTrv::request_status_update() {
  this->maybe_sync_time_();
  this->queue_command_("Shelly.GetStatus", "",
      [this](bool ok, const std::string &json) { this->on_get_status_(ok, json); });
  //this->disconnect_if_idle_();
}

void ShellyBluTrv::start_pairing() {
  ESP_LOGI(TAG, "announce: pairing: requested mode=trv");

  this->is_paired_         = false;
  this->pairing_requested_ = true;
  this->pairing_started_at_ = millis();
  this->save_paired_();
  this->command_queue_.clear();  // meant for the old pairing
  this->set_timeout("trv_pairing_window", TRV_PAIRING_WINDOW_MS, [this]() { this->on_pairing_window_over_(); });
  this->announce_pairing_(true);

  // If currently connected to the TRV, delete its bond after the disconnect (can't delete during SMP)
  if (this->link_is_ours_()) {
    ESP_LOGW(TAG, "state: connection_active=true bond_delete_on_disconnect=true");
    this->bridge_->request_bond_delete_on_disconnect();
    this->disconnect_own_link_();
  } else if (this->bridge_) {
    this->bridge_->delete_bond(this->peer_addr_);
  }
}

// Same frame as the pairing of the other devices. Silent while the pairing calls run: the press has arrived by then.
void ShellyBluTrv::announce_pairing_(bool first) {
  static const char *const FRAME = "==================================================";
  const uint32_t elapsed = millis() - this->pairing_started_at_;
  if (!this->pairing_requested_ || elapsed >= TRV_PAIRING_WINDOW_MS)
    return;
  if (first || !this->connection_active_) {
    ESP_LOGW(TAG, "%s", FRAME);
    ESP_LOGE(TAG, "   >>>  PRESS THE BUTTON ON THE TRV ONCE  <<<");
    ESP_LOGW(TAG, "   device: %s", device_log_label(this->climate_, this->peer_addr_).c_str());
    if (first) {
      ESP_LOGW(TAG, "   press it briefly: holding it for more than 30 s is the factory reset");
      ESP_LOGW(TAG, "   the bridge notices by itself and carries on");
    }
    ESP_LOGW(TAG, "   %us left", (unsigned) ((TRV_PAIRING_WINDOW_MS - elapsed) / 1000));
    ESP_LOGW(TAG, "%s", FRAME);
  }
  this->set_timeout("trv_pairing_reminder", TRV_PAIRING_REMINDER_MS, [this]() { this->announce_pairing_(false); });
}

// Without an end a failed pairing would connect to the TRV again and again. The old bond is gone since the start, so
// the TRV stays unpaired until the next try.
void ShellyBluTrv::on_pairing_window_over_() {
  if (!this->pairing_requested_)
    return;
  this->pairing_requested_ = false;
  this->cancel_timeout("trv_pairing_reminder");
  ESP_LOGW(TAG, "announce: pairing: failed reason=timeout_s=%u mode=trv", (unsigned) (TRV_PAIRING_WINDOW_MS / 1000));
  ESP_LOGW(TAG, "hint: the TRV is not paired now. Press Start Pairing again, then the button on the TRV");
  this->disconnect_own_link_();
}

// ==================== Command Queue ====================

void ShellyBluTrv::queue_command_(const std::string &method, const std::string &params,
                                   RpcCallback callback) {
  QueuedCommand cmd;
  cmd.method   = method;
  cmd.params   = params;
  cmd.callback = callback;
  this->push_command_(std::move(cmd));
}

void ShellyBluTrv::queue_action_(std::function<void()> run) {
  QueuedCommand cmd;
  cmd.run = std::move(run);
  this->push_command_(std::move(cmd));
}

void ShellyBluTrv::push_command_(QueuedCommand &&cmd) {
  if (!this->is_paired_) {
    ESP_LOGW(TAG, "command ignored: the TRV is not paired, press Start Pairing first");
    return;
  }
  const size_t dropped = trv_queue_push(this->command_queue_, std::move(cmd));
  if (dropped != 0)
    ESP_LOGW(TAG, "command queue full (is the TRV out of reach?), dropped the oldest command");

  if (this->bridge_)
    this->bridge_->request_connection(this);
}

void ShellyBluTrv::process_queue_() {
  if (this->command_queue_.empty()) {
    this->disconnect_if_idle_();
    return;
  }
  if (!this->connection_active_ || !this->link_is_ours_()) return;

  auto cmd = this->command_queue_.front();
  this->command_queue_.pop_front();

  if (cmd.run) {
    cmd.run();
    return;
  }

  ESP_LOGD(TAG, "Sending queued command: %s", cmd.method.c_str());
  this->bridge_->send_rpc(cmd.method, trv_send_params(cmd), [this, cb = cmd.callback](bool ok, const std::string &json) {
    // A refused command says nothing about the link: what is waiting still goes out on it.
    if (!ok && shelly_blu_bridge::rpc_refused_code(json) == 0)
      this->link_done_ = true;
    if (cb)
      cb(ok, json);
  });
}

// Reads config, status and device info one after the other on the open connection. The steps must not disconnect on
// their own (a disconnect 100 ms after the first answer cut the chain off): refreshing_ holds that back, and the chain
// disconnects once at its end or when a step fails. With more commands waiting it is put off until the last one is sent.
void ShellyBluTrv::refresh_remote_state_() {
  this->refresh_due_ = !this->command_queue_.empty();
  if (this->refresh_due_) {
    this->disconnect_if_idle_();  // goes on with the queue
    return;
  }
  this->refreshing_ = true;
  this->bridge_->send_rpc("Shelly.GetConfig", "", [this](bool ok, const std::string &json) {
    this->on_get_config_(ok, json);
    if (!ok) {
      this->link_done_ = true;
      this->finish_refresh_();
      return;
    }
    this->bridge_->send_rpc("Shelly.GetStatus", "", [this](bool ok2, const std::string &json2) {
      this->on_get_status_(ok2, json2);
      if (!ok2) {
        this->link_done_ = true;
        this->finish_refresh_();
        return;
      }
      this->bridge_->send_rpc("Shelly.GetDeviceInfo", "", [this](bool ok3, const std::string &json3) {
        this->on_get_device_info_(ok3, json3);
        if (!ok3)
          this->link_done_ = true;
        this->finish_refresh_();
      });
    });
  });
}

void ShellyBluTrv::finish_refresh_() {
  this->refreshing_ = false;
  this->disconnect_if_idle_();
}

// ==================== Preferences ====================

void ShellyBluTrv::save_paired_() {
  this->pref_.save(&this->is_paired_);
}

// ==================== RPC Response Handlers ====================

void ShellyBluTrv::on_get_status_(bool success, const std::string &json) {
  if (!success) { 
    ESP_LOGW(TAG, "GetStatus failed"); 
    this->status_failed_    = true;
    this->status_failed_at_ = millis();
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

  // A TRV that restarted (batteries, reset) has lost its clock: the status says so, and it is set again at once.
  const long trv_time = parse_trv_unixtime(json);
  if (this->time_ != nullptr && trv_time >= 0 && trv_time < TRV_CLOCK_SET_MIN) {
    ESP_LOGI(TAG, "time sync: the TRV's clock is not set (unixtime=%ld), setting it", trv_time);
    this->time_synced_ = false;
    this->maybe_sync_time_();
  }

  if (json.find("\"current_C\":") != std::string::npos)
    this->boost_active_ = parse_trv_boost(json);

  const TrvErrors errors = parse_trv_errors(json);
  if (errors.seen) {
    if (errors.text() != this->errors_.text() || !this->errors_.seen)
      ESP_LOGI(TAG, "state: trv errors=%s", errors.text().c_str());
    this->errors_ = errors;
    this->calibrated_ = !errors.not_calibrated;
  }

  this->initial_status_done_ = true;
  this->status_failed_       = false;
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
    if (!this->is_paired_) this->disconnect_own_link_();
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
  // The bond exists by now and the TRV has answered three calls. A refusal of this last one (logged by the bridge) does
  // not undo that, so it does not fail the pairing.
  if (success || shelly_blu_bridge::rpc_refused_code(json) != 0) {
    ESP_LOGI(TAG, "announce: pairing: success mode=trv bonded=true");
    this->is_paired_         = true;
    this->pairing_requested_ = false;
    this->cancel_timeout("trv_pairing_window");
    this->cancel_timeout("trv_pairing_reminder");
    this->save_paired_();
  } else {
    ESP_LOGW(TAG, "PairingComplete failed!");
    this->disconnect_own_link_();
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
  if (this->valve_sensor_ && this->valve_pos_ >= 0)
    this->valve_sensor_->publish_state(this->valve_pos_);
  if (this->temperature_sensor_ && !std::isnan(this->current_temp_))
    this->temperature_sensor_->publish_state(this->current_temp_);
  if (this->errors_.seen) {
    // Every BTHome packet ends up here: publish only a change, not the same text again and again.
    if (this->errors_sensor_ && (!this->errors_sensor_->has_state() || this->errors_sensor_->state != this->errors_.text()))
      this->errors_sensor_->publish_state(this->errors_.text());
    if (this->problem_sensor_)
      this->problem_sensor_->publish_state(this->errors_.any());
  }
  this->state_callbacks_.call();
}


}  // namespace shelly_blu_trv
}  // namespace esphome
