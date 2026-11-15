#include "shelly_blu_button.h"
#include "common_format.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <cmath>
#include <cstring>

#include "host/ble_gap.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

static const uint32_t BUTTON_STATE_CACHE_MAGIC = 0x53424231UL;
// v2 added remembered_passkey. load_state_cache_() drops any other version, so a device
// coming from v1 simply re-reads its settings on the next device-info read.
static const uint8_t BUTTON_STATE_CACHE_VERSION = 2;

struct ButtonStateCache {
  uint32_t magic;
  uint8_t version;
  uint8_t multiclick_speed;
  uint8_t flags;
  uint8_t max_clicks;
  uint8_t status_byte;
  uint8_t reserved[2];
  // The passkey provisioning last wrote, which is the PIN the device expects from then on.
  // Without this the user has to copy it into ble_passkey by hand or the next bond fails.
  uint32_t remembered_passkey;
};

static const uint8_t CACHE_FLAG_BUZZER_ENABLED = 0x01;
static const uint8_t CACHE_FLAG_BEACON_ENABLED = 0x02;

static const char *const MULTICLICK_OPTIONS[6] = {
  "800 ms",
  "550 ms",
  "300 ms",
  "150 ms",
  "90 ms",
  "55 ms",
};

static uint8_t ui_multiclick_option_to_speed_index(uint8_t ui_index) {
  if (ui_index > 5)
    ui_index = 0;
  return ui_index;
}

static uint8_t speed_index_to_ui_multiclick_option(uint8_t speed_index) {
  if (speed_index > 5)
    speed_index = 0;
  return speed_index;
}

static std::string format_multiclick_speed(uint8_t speed_index) {
  if (speed_index >= 6)
    speed_index = 2;
  char buf[16];
  snprintf(buf, sizeof(buf), "%ums", MULTICLICK_SPEEDS_MS[speed_index]);
  return std::string(buf);
}

void ShellyBluButton::setup() {
  uint32_t hash = 0xBB7E0001UL;
  for (int i = 0; i < 6; i++)
    hash = hash * 31u + peer_addr_[i];

  pref_ = global_preferences->make_preference<uint8_t[16]>(hash);
  state_pref_ = global_preferences->make_preference<ButtonStateCache>(hash ^ 0x5A17000FUL);

  if (!has_encryption_key_) {
    uint8_t stored[16] = {};
    if (pref_.load(&stored)) {
      bool all_zero = true;
      for (int i = 0; i < 16; i++) {
        if (stored[i]) {
          all_zero = false;
          break;
        }
      }
      if (!all_zero) {
        memcpy(encryption_key_, stored, 16);
        has_encryption_key_ = true;
        key_from_flash_ = true;
        ESP_LOGI(TAG, "Loaded encryption key from flash");
      }
    }
  }

  const uint8_t *m = peer_addr_;
  ESP_LOGCONFIG(TAG, "ShellyBluButton %s  enc=%s",
                format_mac(m).c_str(),
                has_encryption_key_ ? "yes" : "no");

  load_state_cache_();
  publish_cached_settings_();
  // The status sensor otherwise stays "unknown" in Home Assistant until the first pairing or config run.
  publish_prov_status_("Idle");
}

void ShellyBluButton::dump_config() {
  ESP_LOGCONFIG(TAG, "Shelly BLU device %s", format_mac(peer_addr_).c_str());
  ESP_LOGCONFIG(TAG, "  Encryption key: %s",
                !has_encryption_key_ ? "none (only unencrypted advertisements are accepted)"
                : key_from_flash_    ? "yes, stored in flash"
                                     : "yes, from the YAML");
  ESP_LOGCONFIG(TAG, "  Bond PIN taken from: %s", ble_passkey_source());
  ESP_LOGCONFIG(TAG, "  Passkey remembered from the last pairing: %s", remembered_passkey_ != 0 ? "yes" : "no");
  ESP_LOGCONFIG(TAG, "  Pairing: %s", prov_phase_to_str((uint8_t) prov_phase_));
}

void ShellyBluButton::set_encryption_key(const std::string &hex_key) {
  if (hex_key.size() != 32) {
    ESP_LOGE(TAG, "set_encryption_key: expected 32 hex chars, got %d", (int) hex_key.size());
    return;
  }
  auto nibble = [](char c) -> uint8_t {
    if (c >= '0' && c <= '9')
      return (uint8_t) (c - '0');
    if (c >= 'a' && c <= 'f')
      return (uint8_t) (c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
      return (uint8_t) (c - 'A' + 10);
    return 0;
  };
  for (int i = 0; i < 16; i++) {
    encryption_key_[i] = (nibble(hex_key[i * 2]) << 4) | nibble(hex_key[i * 2 + 1]);
  }
  has_encryption_key_ = true;
  ESP_LOGD(TAG, "BTHome encryption key configured");
}

uint16_t ShellyBluButton::get_multiclick_delay_ms() const {
  if (multiclick_speed_ > 5)
    return 300;
  return MULTICLICK_SPEEDS_MS[multiclick_speed_];
}

// The key read must not fire before the device has rebooted. Early reconnects are suppressed
// via the timestamp; when the wait is over the user is asked for a press right away.
//
// A device that sends only while its button is pressed (Button1, Button Tough 1, ...) cannot be
// reached by a blind connect: the attempt runs into its 10 s timeout unless a press happens to
// fall inside it, and the bridge sits in an error state meanwhile. For those, wait for the
// advertisement the press causes: needs_connection() is true by then, so the scan callback
// connects at once. Models that must be kicked (read_key_kick_connect_()) get a timer-driven attempt.
void ShellyBluButton::schedule_read_key_(uint32_t delay_ms) {
  read_key_not_before_ms_ = millis() + delay_ms;
  this->set_timeout("prov_read_key_retry", delay_ms, [this]() {
    read_key_not_before_ms_ = 0;
    if (prov_phase_ != ProvPhase::READ_KEY)
      return;
    const bool kick = read_key_kick_connect_();
    announce_action_("PRESS THE BUTTON ONCE", "PRESS THE BUTTON",
                     "the device sends only while you press it",
                     kick ? "if the bridge has not read the key within a few seconds"
                          : "the bridge then reads the new key",
                     prov_time_left_ms_(),
                     /*step=*/prov_requires_pairing_mode_() ? 4 : 3);
    publish_prov_status_("Reading key - press the button once");
    if (kick)
      bridge_->request_connection(this);
  });
}

void ShellyBluButton::cancel_read_key_retry_() {
  read_key_not_before_ms_ = 0;
  this->cancel_timeout("prov_read_key_retry");
}

void ShellyBluButton::on_connected() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluButton::on_connected");
  if (prov_phase_ == ProvPhase::BOND) {
    ESP_LOGD(TAG, "prov: bond: success next_phase=write_passkey");
    cancel_action_reminder_();
    prov_phase_ = ProvPhase::WRITE_PASSKEY;
    announce_prov_step_(prov_requires_pairing_mode_() ? 3 : 2, "bonded");
    publish_prov_status_("Bonded");
    bridge_->disconnect();

  } else if (prov_phase_ == ProvPhase::WRITE_PASSKEY) {
    cancel_action_reminder_();  // the press the banner asked for has arrived
    ESP_LOGD(TAG, "prov: write_passkey: start value=%u", (unsigned) passkey_);
    uint8_t data[4] = {
      (uint8_t) (passkey_ & 0xFF),
      (uint8_t) ((passkey_ >> 8) & 0xFF),
      (uint8_t) ((passkey_ >> 16) & 0xFF),
      (uint8_t) ((passkey_ >> 24) & 0xFF),
    };
    // Write via Write-Without-Response: some devices (e.g. SBRC-005B) apply the
    // passkey but never send a Write Response, so a Write Request would time out
    // even though the value took effect. We therefore don't trust the write ACK and
    // always proceed to READ_KEY, which verifies success by reading back the key.
    bridge_->gatt_write_char(UUID_PASSKEY_LE, data, 4, [this](bool ok) {
      if (ok)
        ESP_LOGD(TAG, "prov: write_passkey: sent next_phase=read_key");
      else
        ESP_LOGW(TAG, "prov: write_passkey: enqueue_failed (verifying via read_key)");
      prov_phase_ = ProvPhase::READ_KEY;
      // Activating encryption reboots the device, and the AES key only exists after that
      // reboot — reading it straight away returns all zeros (SPEC section 6 and 8).
      read_key_attempts_ = 0;
      schedule_read_key_(PROV_KEY_SETTLE_MS);
      // Write-Without-Response has no ACK; give the command time to transmit before
      // dropping the link (same 500ms settle pattern as locate).
      this->set_timeout("prov_write_passkey_settle", 500, [this]() { bridge_->disconnect(); });
    }, /*prefer_no_rsp=*/this->passkey_write_without_response_());

  } else if (prov_phase_ == ProvPhase::READ_KEY) {
    cancel_action_reminder_();  // connected, the press (or the unprompted connect) did its job
    read_key_attempts_++;
    read_key_not_before_ms_ = 0;
    ESP_LOGD(TAG, "prov: read_key: start attempt=%u/%u", read_key_attempts_,
             PROV_KEY_MAX_ATTEMPTS);
    bridge_->gatt_read_char(UUID_ENC_KEY_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
      // Three outcomes worth telling apart. An all-zero key is not a read failure: the
      // characteristic reads 00…00 while encryption is not active yet (SPEC section 6),
      // which after a passkey write simply means the device has not finished rebooting.
      if (!ok || data == nullptr) {
        abort_provisioning_("the encryption key could not be read from the device",
                            "try again; if it keeps failing, factory reset the device");
        bridge_->disconnect();
        return;
      }
      if (len != 16) {
        ESP_LOGW(TAG, "prov: read_key: unexpected length len=%d", len);
        abort_provisioning_("the device returned an encryption key of the wrong size",
                            "the firmware may be unsupported — please report this");
        bridge_->disconnect();
        return;
      }
      bool all_zero = true;
      for (uint16_t i = 0; i < 16; i++) {
        if (data[i] != 0) { all_zero = false; break; }
      }
      if (all_zero) {
        if (read_key_attempts_ < PROV_KEY_MAX_ATTEMPTS) {
          schedule_read_key_(PROV_KEY_RETRY_MS);
          ESP_LOGI(TAG, "prov: read_key: key_still_zero encryption_not_active_yet "
                        "retry_in_s=%u attempt=%u/%u",
                   (unsigned) (PROV_KEY_RETRY_MS / 1000), read_key_attempts_,
                   PROV_KEY_MAX_ATTEMPTS);
        } else {
          ESP_LOGW(TAG, "prov: read_key: still zero after %u attempts passkey=%u "
                        "ble_passkey=%u",
                   read_key_attempts_, (unsigned) passkey_, (unsigned) ble_passkey_);
          if (!supports_encrypted_bthome_()) {
            // Not a failure to fix: this model simply never encrypts.
            abort_provisioning_("this model never advertises encrypted BTHome, so no key "
                                "will ever be produced",
                                "run it without encryption_key — its events parse fine "
                                "unencrypted");
          } else {
            // The passkey write was acknowledged but the device stayed unencrypted. By far
            // the most common cause is writing back the PIN the device already uses.
            abort_provisioning_("the device is still unencrypted — the passkey write "
                                "changed nothing",
                                "passkey must differ from the PIN the device uses right "
                                "now (ble_passkey)");
          }
        }
        bridge_->disconnect();
        return;
      }
      memcpy(encryption_key_, data, 16);
      has_encryption_key_ = true;
      key_from_flash_ = true;
      save_key_to_flash_();
      finish_provisioning_();
      bridge_->disconnect();
    });

  } else if (config_phase_ == ButtonConfigPhase::MULTICLICK) {
    ESP_LOGD(TAG, "config: multiclick: connected write_start=true");
    write_multiclick_speed();

  } else if (config_phase_ == ButtonConfigPhase::BUZZER) {
    if (config_discovery_started_) {
      ESP_LOGD(TAG, "ble: discovery_complete discovered=%d",
               buzzer_char_handle_ != 0 ? 1 : 0);
      config_discovery_started_ = false;
      discover_buzzer_characteristic();
    } else {
      ESP_LOGD(TAG, "config: buzzer: connected discovery_start=true");
      this->config_discovery_started_ = true;
      this->bridge_->nimble_exchange_mtu_();
    }

  } else if (config_phase_ == ButtonConfigPhase::BEACON) {
    if (config_discovery_started_) {
      ESP_LOGD(TAG, "ble: discovery_complete discovered=%d",
               beacon_char_handle_ != 0 ? 1 : 0);
      config_discovery_started_ = false;
      discover_beacon_characteristic();
    } else {
      ESP_LOGD(TAG, "config: beacon: connected discovery_start=true");
      this->config_discovery_started_ = true;
      this->bridge_->nimble_exchange_mtu_();
    }

  } else if (config_phase_ == ButtonConfigPhase::LOCATE) {
    // UUID-based GATT write does its own discovery; no MTU two-step needed.
    handle_locate_();

  } else if (config_phase_ == ButtonConfigPhase::SYNC_TIME) {
    if (config_discovery_started_) {
      ESP_LOGD(TAG, "ble: discovery_complete discovered=%d",
               time_char_handle_ != 0 ? 1 : 0);
      config_discovery_started_ = false;
      discover_time_characteristic();
    } else {
      ESP_LOGD(TAG, "config: time_sync: connected discovery_start=true");
      this->config_discovery_started_ = true;
      this->bridge_->nimble_exchange_mtu_();
    }
  } else if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    if (config_discovery_started_) {
      bool require_encryption = require_encryption_for_device_info_();
      ESP_LOGD(TAG, "device_info: connected waiting_encryption=%s",
               require_encryption ? "required" : "best_effort");
      config_discovery_started_ = false;
      this->set_timeout("device_info_wait", 2000, [this]() {
        uint16_t conn_handle = this->bridge_->get_conn_handle();
        struct ble_gap_conn_desc desc;
        bool encrypted = (ble_gap_conn_find(conn_handle, &desc) == 0 && desc.sec_state.encrypted);
        bool require_encryption = require_encryption_for_device_info_();

        if (encrypted) {
          ESP_LOGD(TAG, "device_info: encryption_confirmed=true");
        } else {
          if (require_encryption) {
            ESP_LOGE(TAG, "announce: device_info: failed reason=encryption_not_established");
            config_phase_ = ButtonConfigPhase::NONE;
            this->bridge_->disconnect();
            return;
          }
          ESP_LOGW(TAG, "device_info: encryption_confirmed=false continuing_with_fallback=true");
        }
        this->discover_firmware_version();
      });
    } else {
      ESP_LOGD(TAG, "config: device_info: connected discovery_start=true");
      this->config_discovery_started_ = true;
      this->bridge_->nimble_exchange_mtu_();
    }
  } else if (config_phase_ == ButtonConfigPhase::FACTORY_RESET) {
    // UUID-based GATT write does its own discovery; no MTU two-step needed.
    handle_factory_reset_();
  } else if (config_phase_ == ButtonConfigPhase::BTHOME_SAMPLE) {
    handle_bthome_sample_read_();
  } else if (config_phase_ == ButtonConfigPhase::DEVICE_SETTINGS) {
    // The wait for the press is over, whichever advertisement connected us: on a model that
    // sends a connectable beacon (SBHT-203C, every 60 s) the connect can come before any press.
    waiting_for_button_press_ = false;
    cancel_action_reminder_();
    this->cancel_timeout("config_button_press_timeout");
    on_device_settings_connected_();
  }

  ESP_LOGD(TAG, "Firmware check: prov=%s config=%s sensor=%p read=%d",
           prov_phase_to_str((uint8_t) prov_phase_), config_phase_to_str((uint8_t) config_phase_),
           firmware_version_sensor_, firmware_version_read_ ? 1 : 0);

  if (prov_phase_ == ProvPhase::NONE && config_phase_ == ButtonConfigPhase::NONE) {
    if (firmware_version_sensor_ != nullptr && !firmware_version_read_) {
      ESP_LOGD(TAG, "device_info: auto_read_firmware start");
      discover_firmware_version();
    }
  }
}

void ShellyBluButton::on_disconnected() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluButton::on_disconnected");
  waiting_for_button_press_ = false;
  this->cancel_timeout("config_button_press_timeout");
  this->cancel_timeout("multiclick_button_press_timeout");
  this->cancel_timeout("multiclick_verify_start");
  this->cancel_timeout("multiclick_verify_retry");
  this->cancel_timeout("multiclick_verify_watchdog");
  this->cancel_timeout("max_clicks_button_press_timeout");
  this->cancel_timeout("device_info_wait");
  this->cancel_timeout("read_device_info_button_press_timeout");

  ESP_LOGD(TAG, "state: disconnected prov_phase=%s config_phase=%s",
           prov_phase_to_str((uint8_t) prov_phase_), config_phase_to_str((uint8_t) config_phase_));

  if (prov_phase_ == ProvPhase::BOND && prov_gate_active_()) {
    // Still waiting for the user to put the device into pairing mode; this disconnect is
    // not ours. Leave the gate and its timeout alone.
    ESP_LOGD(TAG, "state: disconnect ignored, provisioning still waiting for the user");

  } else if (prov_phase_ == ProvPhase::BOND) {
    // Three distinguishable causes, and the user can only act on the right one: the
    // device was not in pairing mode, we never heard from it at all, or the bond itself
    // was refused while it was.
    ESP_LOGW(TAG, "prov: bond failed pairing_mode=%s shelly_mfg_data=%s",
             saw_pairing_mode_ ? "yes" : "no", saw_shelly_mfg_data_ ? "seen" : "never_seen");
    if (!saw_shelly_mfg_data_) {
      abort_provisioning_("the device refused the connection and never advertised to us",
                          "check the MAC address and move the device closer");
    } else if (!saw_pairing_mode_) {
      abort_provisioning_("the device refused the connection — it was not in pairing mode",
                          "hold its button until pairing mode starts, then try again");
    } else {
      abort_provisioning_("the device refused to bond",
                          "factory reset the device, then try again");
    }

  } else if (prov_phase_ == ProvPhase::WRITE_PASSKEY) {
    if (!prov_requires_button_press_()) {
      // Model provisions in one run — reconnect immediately, as before.
      ESP_LOGD(TAG, "prov: bond: done next_phase=write_passkey reconnect_expected=true");
      // But a device that sends only while its button is pressed cannot be reconnected until then.
      // Nothing aborts here (the run watchdog covers it); the banner and the status say what to do.
      announce_action_("PRESS THE BUTTON ONCE", "PRESS THE BUTTON",
                       "the device sends only while you press it",
                       "the bridge then writes the new passkey", prov_time_left_ms_(),
                       /*step=*/prov_requires_pairing_mode_() ? 3 : 2);
      publish_prov_status_("Bonded - press the button once");
      return;
    }
    // The device only accepts the passkey after a physical press. Stay passive until it
    // arrives: needs_connection() returns false while this flag is set, so the bridge
    // will not reconnect on the next advertisement.
    waiting_for_prov_press_ = true;
    prov_press_wait_started_ms_ = millis();
    announce_action_("PRESS THE BUTTON ONCE", "PRESS THE BUTTON",
                     "a short press — the device applies the passkey only then",
                     nullptr, PROV_PRESS_TIMEOUT_MS,
                     /*step=*/prov_requires_pairing_mode_() ? 3 : 2);
    publish_prov_status_("Press the button");
    this->set_timeout("prov_press_timeout", PROV_PRESS_TIMEOUT_MS, [this]() {
      if (!waiting_for_prov_press_)
        return;
      abort_provisioning_("no button press arrived within 30s",
                          "press the device button while the bridge asks for it");
    });

  } else if (prov_phase_ == ProvPhase::READ_KEY) {
    ESP_LOGD(TAG, "prov: write_passkey: done reconnect_expected=true settle_ms=%u",
             (unsigned) PROV_KEY_SETTLE_MS);
    publish_prov_status_("Waiting for reboot");
  } else if (config_phase_ == ButtonConfigPhase::MULTICLICK) {
    if (pending_multiclick_write_) {
      pending_multiclick_write_ = false;
      verify_multiclick_after_write_ = false;
      multiclick_verify_reads_remaining_ = 0;
      desired_multiclick_speed_ = multiclick_speed_;
      publish_multiclick_entities_();
    }
    finish_config_("done");
    config_discovery_started_ = false;
  } else if (config_phase_ == ButtonConfigPhase::BUZZER) {
    if (pending_buzzer_write_ && buzzer_switch_entity_ != nullptr)
      buzzer_switch_entity_->publish_state(buzzer_enabled_);
    pending_buzzer_write_ = false;
    finish_config_("done");
    config_discovery_started_ = false;
    buzzer_char_handle_ = 0;

  } else if (config_phase_ == ButtonConfigPhase::BEACON) {
    if (pending_beacon_write_ && beacon_switch_entity_ != nullptr)
      beacon_switch_entity_->publish_state(beacon_enabled_);
    pending_beacon_write_ = false;
    finish_config_("done");
    config_discovery_started_ = false;
    beacon_char_handle_ = 0;

  } else if (config_phase_ == ButtonConfigPhase::LOCATE) {
    finish_config_("done");
    config_discovery_started_ = false;

  } else if (config_phase_ == ButtonConfigPhase::SYNC_TIME) {
    finish_config_("done");
    config_discovery_started_ = false;
    time_char_handle_ = 0;

  } else if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    finish_config_("done");
    config_discovery_started_ = false;
    device_info_step_ = DeviceInfoReadStep::IDLE;

  } else if (config_phase_ == ButtonConfigPhase::FACTORY_RESET) {
    // Disconnect (typically expected Status 19) completes the factory reset.
    finish_config_("done");
    config_discovery_started_ = false;

  } else if (config_phase_ == ButtonConfigPhase::BTHOME_SAMPLE) {
    finish_config_("done");
    config_discovery_started_ = false;

  } else if (config_phase_ == ButtonConfigPhase::DEVICE_SETTINGS) {
    on_device_settings_ended_(/*connected=*/true);
    finish_config_("done");
    config_discovery_started_ = false;
  }
}

bool ShellyBluButton::on_status_19_disconnect() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluButton::on_status_19_disconnect");
  // Factory reset makes the device reset and drop the link with Status 19 — expected.
  if (config_phase_ == ButtonConfigPhase::FACTORY_RESET) {
    ESP_LOGI(TAG, "announce: factory_reset: status_19_expected confirmed");
    return true;
  }
  // Some devices (the Button Tough 1) drop the link themselves right after the passkey write, to
  // reboot into encrypted mode. The phase has moved on to READ_KEY by then and no read has started.
  if (prov_phase_ == ProvPhase::READ_KEY && read_key_attempts_ == 0) {
    ESP_LOGD(TAG, "prov: write_passkey: status_19_expected device is rebooting");
    return true;
  }
  return false;
}

void ShellyBluButton::on_bthome_data(const BtHomeData &data) {
  if (!data.valid)
    return;

  // Provisioning gate: the device applies the BTHome passkey only after a physical press.
  // Any button event counts — the device reports the press through BTHome, which is the
  // only signal we get while staying passive.
  if (waiting_for_prov_press_ && data.has_button_event) {
    const uint32_t waited_ms = millis() - prov_press_wait_started_ms_;
    waiting_for_prov_press_ = false;
    this->cancel_timeout("prov_press_timeout");
    cancel_action_reminder_();
    ESP_LOGD(TAG, "prov: press detected wait_ms=%u", (unsigned) waited_ms);
    announce_prov_step_(prov_requires_pairing_mode_() ? 4 : 3,
                        "press seen, writing the passkey");
    publish_prov_status_("Writing passkey");
    bridge_->request_connection(this);
    return;
  }

  if (waiting_for_button_press_ && data.has_button_event && data.button_event == static_cast<uint8_t>(ButtonEvent::PRESS)) {
    if (config_phase_ == ButtonConfigPhase::NONE) {
      ESP_LOGW(TAG, "config: ignoring stale waiting-for-press flag (no active phase)");
      cancel_action_reminder_();
      waiting_for_button_press_ = false;
      this->cancel_timeout("config_button_press_timeout");
      this->cancel_timeout("multiclick_button_press_timeout");
      this->cancel_timeout("max_clicks_button_press_timeout");
      this->cancel_timeout("read_device_info_button_press_timeout");
      return;
    }

    ESP_LOGD(TAG, "config: %s press detected", config_phase_to_str((uint8_t) config_phase_));
    action_done_("button press received, applying the change");
    waiting_for_button_press_ = false;
    this->cancel_timeout("config_button_press_timeout");
    this->cancel_timeout("multiclick_button_press_timeout");
    this->cancel_timeout("max_clicks_button_press_timeout");
    this->cancel_timeout("read_device_info_button_press_timeout");

    ESP_LOGD(TAG, "config: phase=%s needs_encryption=%d",
             config_phase_to_str((uint8_t) config_phase_), needs_encryption() ? 1 : 0);

    uint32_t before_request = millis();
    bridge_->request_connection(this);
    uint32_t after_request = millis();
    ESP_LOGD(TAG, "state: request_connection_ms=%u", (unsigned) (after_request - before_request));
    return;
  }

  if (!std::isnan(data.battery) && data.battery != battery_) {
    battery_ = data.battery;
    if (battery_sensor_)
      battery_sensor_->publish_state(battery_);
    ESP_LOGD(TAG, "Battery: %.0f%%", battery_);
  }

  if (!data.has_button_event)
    return;

  if (data.packet_id == last_packet_id_)
    return;
  last_packet_id_ = data.packet_id;
  last_event_ = data.button_event;

  if (data.button_event == static_cast<uint8_t>(ButtonEvent::NONE))
    return;

  const uint8_t *m = this->peer_addr_;
  ESP_LOGD(TAG, "Button [%s] event: %s (0x%02X)",
           format_mac(m).c_str(),
           event_to_str(data.button_event), data.button_event);

  switch (static_cast<ButtonEvent>(data.button_event)) {
    case ButtonEvent::PRESS:
      press_cb_.call();
      break;
    case ButtonEvent::DOUBLE_PRESS:
      double_press_cb_.call();
      break;
    case ButtonEvent::TRIPLE_PRESS:
      triple_press_cb_.call();
      break;
    case ButtonEvent::LONG_PRESS:
      long_press_cb_.call();
      break;
    case ButtonEvent::HOLD:
    case ButtonEvent::HOLD_LEGACY:
      hold_cb_.call();
      break;
    case ButtonEvent::LONG_DOUBLE_PRESS:
    case ButtonEvent::LONG_TRIPLE_PRESS:
      // Known events with no single-button callback; the multi-button models dispatch them per button.
      break;
    default:
      ESP_LOGW(TAG, "Unknown button event: 0x%02X", data.button_event);
      break;
  }
}

const char *ShellyBluButton::event_to_str(uint8_t event) {
  switch (event) {
    case 0x00:
      return "none";
    case 0x01:
      return "press";
    case 0x02:
      return "double_press";
    case 0x03:
      return "triple_press";
    case 0x04:
      return "long_press";
    case 0x05:
      return "long_double_press";
    case 0x06:
      return "long_triple_press";
    case 0x80:
      return "hold";
    case 0xFE:
      return "hold (legacy)";
    default:
      return "unknown";
  }
}

void ShellyBluButton::remember_passkey_(uint32_t passkey) {
  if (remembered_passkey_ == passkey)
    return;
  remembered_passkey_ = passkey;
  save_state_cache_();
}

void ShellyBluButton::save_state_cache_() {
  ButtonStateCache cache{};
  cache.magic = BUTTON_STATE_CACHE_MAGIC;
  cache.version = BUTTON_STATE_CACHE_VERSION;
  cache.multiclick_speed = multiclick_speed_;
  cache.flags = 0;
  if (buzzer_enabled_)
    cache.flags |= CACHE_FLAG_BUZZER_ENABLED;
  if (beacon_enabled_)
    cache.flags |= CACHE_FLAG_BEACON_ENABLED;
  cache.max_clicks = max_clicks_;
  cache.status_byte = status_byte_;
  cache.remembered_passkey = remembered_passkey_;
  state_pref_.save(&cache);
}

void ShellyBluButton::load_state_cache_() {
  ButtonStateCache cache{};
  if (!state_pref_.load(&cache))
    return;
  if (cache.magic != BUTTON_STATE_CACHE_MAGIC || cache.version != BUTTON_STATE_CACHE_VERSION)
    return;

  remembered_passkey_ = cache.remembered_passkey;
  if (remembered_passkey_ != 0) {
    ESP_LOGI(TAG, "state: using the passkey from the last provisioning (%u)",
             (unsigned) remembered_passkey_);
  }
  if (cache.multiclick_speed <= 5)
    multiclick_speed_ = cache.multiclick_speed;
  buzzer_enabled_ = (cache.flags & CACHE_FLAG_BUZZER_ENABLED) != 0;
  beacon_enabled_ = (cache.flags & CACHE_FLAG_BEACON_ENABLED) != 0;
  desired_buzzer_enabled_ = buzzer_enabled_;
  desired_beacon_enabled_ = beacon_enabled_;
  max_clicks_ = cache.max_clicks;
  status_byte_ = cache.status_byte;
}

void ShellyBluButton::restore_switch_entities_() {
  if (buzzer_switch_entity_ != nullptr)
    buzzer_switch_entity_->publish_state(buzzer_enabled_);
  if (beacon_switch_entity_ != nullptr)
    beacon_switch_entity_->publish_state(beacon_enabled_);
}

void ShellyBluButton::publish_cached_settings_() {
  publish_multiclick_entities_();
  publish_max_clicks_entities_();
  restore_switch_entities_();
}

void ShellyBluButton::publish_multiclick_entities_() {
  if (multiclick_speed_sensor_ != nullptr)
    multiclick_speed_sensor_->publish_state(format_multiclick_speed(multiclick_speed_));
  if (multiclick_select_entity_ != nullptr && multiclick_speed_ < 6) {
    uint8_t ui_index = speed_index_to_ui_multiclick_option(multiclick_speed_);
    multiclick_select_entity_->publish_state(MULTICLICK_OPTIONS[ui_index]);
  }
}

void ShellyBluButton::publish_max_clicks_entities_() {
  if (max_clicks_sensor_ != nullptr) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%u", max_clicks_);
    max_clicks_sensor_->publish_state(buf);
  }
}

void ShellyBluButtonMulticlickSelect::control(const std::string &value) {
  if (!device_)
    return;

  for (uint8_t i = 0; i < 6; i++) {
    if (value == MULTICLICK_OPTIONS[i]) {
      device_->set_multiclick_speed(ui_multiclick_option_to_speed_index(i));
      return;
    }
  }
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
