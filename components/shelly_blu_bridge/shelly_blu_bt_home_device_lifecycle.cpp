#include "shelly_blu_bt_home_device.h"
#include "common_format.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <cmath>
#include <cstring>

#include "host/ble_gap.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

void ShellyBluBtHomeDevice::setup() {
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
  if (device_info_task_ != nullptr)
    device_info_task_->publish_max_clicks();
  beacon_task_.publish_state();
  this->publish_cached_settings_();
  // The status sensor otherwise stays "unknown" in Home Assistant until the first pairing or config run.
  publish_prov_status_("Idle");
}

void ShellyBluBtHomeDevice::dump_config() {
  ESP_LOGCONFIG(TAG, "Shelly BLU device %s", format_mac(peer_addr_).c_str());
  ESP_LOGCONFIG(TAG, "  Encryption key: %s",
                !has_encryption_key_ ? "none (only unencrypted advertisements are accepted)"
                : key_from_flash_    ? "yes, stored in flash"
                                     : "yes, from the YAML");
  ESP_LOGCONFIG(TAG, "  Bond PIN taken from: %s", ble_passkey_source());
  ESP_LOGCONFIG(TAG, "  Passkey remembered from the last pairing: %s", remembered_passkey_ != 0 ? "yes" : "no");
  ESP_LOGCONFIG(TAG, "  Pairing: %s", prov_phase_to_str((uint8_t) prov_task_.phase()));
}

void ShellyBluBtHomeDevice::set_encryption_key(const std::string &hex_key) {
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

void ShellyBluBtHomeDevice::store_key(const uint8_t *key16) {
  memcpy(encryption_key_, key16, 16);
  has_encryption_key_ = true;
  key_from_flash_ = true;
  save_key_to_flash_();
}

void ShellyBluBtHomeDevice::notify_pairing_finished(bool success) {
  // A run mostly ends in a GATT callback, so in the NimBLE task, and these are the user's automations: they switch
  // lights and publish entities, which is only allowed in loop(). Queued after the save of the key and the passkey,
  // so an automation finds both stored.
  this->defer([this, success]() {
    pairing_finished_cb_.call(success);
    if (bridge_ != nullptr)
      bridge_->report_pairing_finished(success);
  });
}

void ShellyBluBtHomeDevice::on_connected() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBtHomeDevice::on_connected");
  config_connect_failures_ = 0;
  if (config_phase_ != ButtonConfigPhase::NONE && !prov_task_.active())
    this->arm_config_session_watchdog_();
  if (config_phase_ != ButtonConfigPhase::NONE && waiting_for_button_press_) {
    // A model that needs no press connects when it advertises: the wait for the press is over.
    waiting_for_button_press_ = false;
    cancel_action_reminder_();
    this->cancel_timeout("config_button_press_timeout");
    this->cancel_timeout("multiclick_button_press_timeout");
    this->cancel_timeout("read_device_info_button_press_timeout");
  }
  if (prov_task_.active()) {
    prov_task_.on_connected(*this);

  } else if (config_phase_ == ButtonConfigPhase::MULTICLICK) {
    runner_.on_connected();

  } else if (config_phase_ == ButtonConfigPhase::BUZZER || config_phase_ == ButtonConfigPhase::BEACON) {
    runner_.on_connected();

  } else if (config_phase_ == ButtonConfigPhase::LOCATE) {
    // UUID-based GATT write does its own discovery; no MTU two-step needed.
    runner_.on_connected();

  } else if (config_phase_ == ButtonConfigPhase::SYNC_TIME) {
    runner_.on_connected();
  } else if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    runner_.on_connected();
  } else if (config_phase_ == ButtonConfigPhase::FACTORY_RESET) {
    // UUID-based GATT write does its own discovery; no MTU two-step needed.
    runner_.on_connected();
  } else if (config_phase_ == ButtonConfigPhase::BTHOME_SAMPLE) {
    runner_.on_connected();
  } else if (config_phase_ == ButtonConfigPhase::DEVICE_SETTINGS) {
    // The wait for the press is over, whichever advertisement connected us: on a model that
    // sends a connectable beacon (SBHT-203C, every 60 s) the connect can come before any press.
    waiting_for_button_press_ = false;
    cancel_action_reminder_();
    this->cancel_timeout("config_button_press_timeout");
    runner_.on_connected();
  }

  if (!prov_task_.active() && config_phase_ == ButtonConfigPhase::NONE)
    this->on_idle_connected_();
}

void ShellyBluBtHomeDevice::on_disconnected() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBtHomeDevice::on_disconnected");
  waiting_for_button_press_ = false;
  this->cancel_timeout("config_button_press_timeout");
  this->cancel_timeout("multiclick_button_press_timeout");
  this->cancel_timeout("multiclick_verify_start");
  this->cancel_timeout("multiclick_verify_retry");
  this->cancel_timeout("multiclick_verify_watchdog");
  this->cancel_timeout("device_info_wait");
  this->cancel_timeout("read_device_info_button_press_timeout");

  ESP_LOGD(TAG, "state: disconnected prov_phase=%s config_phase=%s",
           prov_phase_to_str((uint8_t) prov_task_.phase()), config_phase_to_str((uint8_t) config_phase_));

  if (prov_task_.active()) {
    prov_task_.on_disconnected(*this, true);
  } else if (config_phase_ == ButtonConfigPhase::MULTICLICK) {
    runner_.on_disconnected(true);
  } else if (config_phase_ == ButtonConfigPhase::BUZZER || config_phase_ == ButtonConfigPhase::BEACON) {
    runner_.on_disconnected(true);

  } else if (config_phase_ == ButtonConfigPhase::LOCATE) {
    runner_.on_disconnected(true);

  } else if (config_phase_ == ButtonConfigPhase::SYNC_TIME) {
    runner_.on_disconnected(true);

  } else if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    runner_.on_disconnected(true);

  } else if (config_phase_ == ButtonConfigPhase::FACTORY_RESET) {
    // Disconnect (typically expected Status 19) completes the factory reset.
    runner_.on_disconnected(true);

  } else if (config_phase_ == ButtonConfigPhase::BTHOME_SAMPLE) {
    runner_.on_disconnected(true);

  } else if (config_phase_ == ButtonConfigPhase::DEVICE_SETTINGS) {
    runner_.on_disconnected(true);
  }
  prov_task_.end_gate_after_disconnect();
}

void ShellyBluBtHomeDevice::on_connect_failed() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBtHomeDevice::on_connect_failed");
  prov_task_.on_connect_failed();
  if (prov_task_.active() || config_phase_ == ButtonConfigPhase::NONE)
    return;
  // A config task whose connect attempt timed out: no link will come, so neither on_connected() nor on_disconnected()
  // follows and the task would stay "running" for ever. The bridge connects again on the device's next advertisement,
  // so one failure is allowed; the second, or a minute without a further attempt, ends the task with a message.
  // Runs in the BLE task: the rest happens in the main loop.
  this->defer([this]() {
    if (config_phase_ == ButtonConfigPhase::NONE || !runner_.busy())
      return;
    if (++config_connect_failures_ >= 2) {
      this->fail_config_connect_();
      return;
    }
    this->set_timeout("config_connect_watchdog", 60000, [this]() { this->fail_config_connect_(); });
  });
}

// Ends a config task whose link stays up without the task ever finishing (a read that never answers, a reply the
// task does not handle). The link is dropped too: while a config task is active the connection counts as in use, so
// the idle timeout never closes it, and the bridge would hold on to this device for ever and stop scanning.
void ShellyBluBtHomeDevice::arm_config_session_watchdog_() {
  // on_connected() runs in the BLE task: the timer is set from the main loop.
  this->defer([this]() {
    this->set_timeout("config_session_watchdog", CONFIG_SESSION_TIMEOUT_MS, [this]() {
      if (config_phase_ == ButtonConfigPhase::NONE || !runner_.busy())
        return;
      ESP_LOGW(TAG, "config: %s: no end after %u s, giving up", config_phase_to_str((uint8_t) config_phase_),
               (unsigned) (CONFIG_SESSION_TIMEOUT_MS / 1000));
      this->task_fail(runner_.active(), "the device stopped answering",
                      "try again; if it keeps happening, pair the device again");
      this->get_bridge()->disconnect();
    });
  });
}

void ShellyBluBtHomeDevice::fail_config_connect_() {
  if (config_phase_ == ButtonConfigPhase::NONE || !runner_.busy())
    return;
  this->task_fail(runner_.active(), "the device did not accept the connection",
                  "it only connects for a moment after it was woken: press its button and try again");
}

bool ShellyBluBtHomeDevice::on_status_19_disconnect() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBtHomeDevice::on_status_19_disconnect");
  // Factory reset makes the device reset and drop the link with Status 19 — expected.
  if (runner_.on_status_19())
    return true;
  return prov_task_.on_status_19(*this);
}

void ShellyBluBtHomeDevice::release_config_gate_() {
  action_done_("button press received, applying the change");
  waiting_for_button_press_ = false;
  this->cancel_timeout("config_button_press_timeout");
  this->cancel_timeout("multiclick_button_press_timeout");
  this->cancel_timeout("read_device_info_button_press_timeout");

  ESP_LOGD(TAG, "config: phase=%s needs_encryption=%d",
           config_phase_to_str((uint8_t) config_phase_), needs_encryption() ? 1 : 0);

  uint32_t before_request = millis();
  bridge_->request_connection(this);
  uint32_t after_request = millis();
  ESP_LOGD(TAG, "state: request_connection_ms=%u", (unsigned) (after_request - before_request));
}

// With the wrong key the press itself cannot be read, but a frame at all means the device is awake.
// Without this a hard press gate would never open for a device whose key is stale.
void ShellyBluBtHomeDevice::release_gate_on_unreadable_frame_() {
  if (waiting_for_button_press_ && config_phase_ != ButtonConfigPhase::NONE && profile().press_gate_blocks_connect) {
    ESP_LOGD(TAG, "config: %s: frame without a readable event, taking it as the press",
             config_phase_to_str((uint8_t) config_phase_));
    release_config_gate_();
  }
}

// A device that was factory reset sends plain frames while the bridge still has its old key: pairing it
// again has to work, so the press gates take such a frame. Nothing else of it is used.
void ShellyBluBtHomeDevice::on_unencrypted_frame(const BtHomeData &data) {
  if (!unencrypted_warned_) {
    unencrypted_warned_ = true;
    ESP_LOGW(TAG, "announce: frame_ignored reason=unencrypted_with_key mac=%s", format_mac(peer_addr_).c_str());
    ESP_LOGW(TAG, "hint: this device has a key but sends plain advertisements. After a factory reset pair it "
                  "again; if the key is from the YAML and the device never encrypts, remove encryption_key");
  }
  if (prov_task_.on_bthome_data(data))
    return;
  if (waiting_for_button_press_ && config_phase_ != ButtonConfigPhase::NONE && data.has_button_event &&
      data.button_event == BUTTON_EVENT_PRESS) {
    release_config_gate_();
    return;
  }
  this->release_gate_on_unreadable_frame_();
}

void ShellyBluBtHomeDevice::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    // The frame did not verify: almost always a key that does not belong to this device. Say so once,
    // instead of going quiet.
    if (prov_task_.active()) {
      // The device may already encrypt with the key provisioning is about to read: not a wrong key.
    } else if (mic_failure_count_++ == 0) {
      ESP_LOGW(TAG, "announce: decrypt_failed reason=mic_mismatch");
      ESP_LOGW(TAG, "hint: encryption_key does not match this device — pair it again with its provisioning "
                    "button (the device then reads its key out), or remove encryption_key from the YAML");
    }
    this->release_gate_on_unreadable_frame_();
    return;
  }
  if (!data.valid)
    return;
  mic_failure_count_ = 0;  // the key works: a later mismatch gets its hint again

  // Provisioning gate: the device applies the BTHome passkey only after a physical press.
  if (prov_task_.on_bthome_data(data))
    return;

  if (waiting_for_button_press_ && data.has_button_event && data.button_event == BUTTON_EVENT_PRESS) {
    if (config_phase_ == ButtonConfigPhase::NONE) {
      ESP_LOGW(TAG, "config: ignoring stale waiting-for-press flag (no active phase)");
      cancel_action_reminder_();
      waiting_for_button_press_ = false;
      this->cancel_timeout("config_button_press_timeout");
      this->cancel_timeout("multiclick_button_press_timeout");
      this->cancel_timeout("read_device_info_button_press_timeout");
      return;
    }

    ESP_LOGD(TAG, "config: %s press detected", config_phase_to_str((uint8_t) config_phase_));
    release_config_gate_();
    return;
  }

  if (!std::isnan(data.battery) && data.battery != battery_) {
    battery_ = data.battery;
    if (battery_sensor_)
      battery_sensor_->publish_state(battery_);
    ESP_LOGD(TAG, "Battery: %.0f%%", battery_);
  }

  this->on_bthome_events_(data);
}

void ShellyBluBtHomeDevice::remember_passkey_(uint32_t passkey) {
  if (remembered_passkey_ == passkey)
    return;
  remembered_passkey_ = passkey;
  request_state_cache_save_();
}

void ShellyBluBtHomeDevice::save_state_cache_() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBtHomeDevice::save_state_cache_");
  ButtonStateCache cache{};
  cache.magic = BUTTON_STATE_CACHE_MAGIC;
  cache.version = BUTTON_STATE_CACHE_VERSION;
  cache.remembered_passkey = remembered_passkey_;
  if (beacon_task_.enabled())
    cache.flags |= CACHE_FLAG_BEACON_ENABLED;
  if (device_info_task_ != nullptr) {
    cache.max_clicks = device_info_task_->max_clicks();
    cache.status_byte = device_info_task_->status_byte();
  }
  this->fill_state_cache_(cache);
  state_pref_.save(&cache);
}

void ShellyBluBtHomeDevice::load_state_cache_() {
  ButtonStateCache cache{};
  if (!state_pref_.load(&cache))
    return;
  if (cache.magic != BUTTON_STATE_CACHE_MAGIC || cache.version != BUTTON_STATE_CACHE_VERSION)
    return;

  remembered_passkey_ = cache.remembered_passkey;
  if (remembered_passkey_ != 0) {
    ESP_LOGI(TAG, "state: using the passkey from the last provisioning");
  }
  beacon_task_.restore((cache.flags & CACHE_FLAG_BEACON_ENABLED) != 0);
  if (device_info_task_ != nullptr)
    device_info_task_->restore(cache.max_clicks, cache.status_byte);
  this->apply_state_cache_(cache);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
