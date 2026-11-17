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
  ESP_LOGCONFIG(TAG, "  Pairing: %s", prov_phase_to_str((uint8_t) prov_task_.phase()));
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
  if (multiclick_task_.speed() > 5)
    return 300;
  return MULTICLICK_SPEEDS_MS[multiclick_task_.speed()];
}

void ShellyBluButton::store_key(const uint8_t *key16) {
  memcpy(encryption_key_, key16, 16);
  has_encryption_key_ = true;
  key_from_flash_ = true;
  save_key_to_flash_();
}

void ShellyBluButton::notify_pairing_finished(bool success) {
  pairing_finished_cb_.call(success);
  if (bridge_ != nullptr)
    bridge_->report_pairing_finished(success);
}

void ShellyBluButton::on_connected() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluButton::on_connected");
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

  if (!prov_task_.active() && config_phase_ == ButtonConfigPhase::NONE) {
    if (device_info_task_.has_firmware_sensor() && !device_info_task_.firmware_read()) {
      ESP_LOGD(TAG, "device_info: auto_read_firmware start");
      device_info_task_.auto_read_firmware(*this);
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

bool ShellyBluButton::on_status_19_disconnect() {
  SHELLY_BLU_THREAD_CHECK("ShellyBluButton::on_status_19_disconnect");
  // Factory reset makes the device reset and drop the link with Status 19 — expected.
  if (runner_.on_status_19())
    return true;
  return prov_task_.on_status_19(*this);
}

void ShellyBluButton::release_config_gate_() {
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

void ShellyBluButton::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    // The frame did not verify: almost always a key that does not belong to this device. Say so once,
    // instead of going quiet.
    if (mic_failure_count_++ == 0) {
      ESP_LOGW(TAG, "announce: decrypt_failed reason=mic_mismatch");
      ESP_LOGW(TAG, "hint: encryption_key does not match this device — read it from the device "
                    "(read_button / provisioning) or factory reset it");
    }
    // With the wrong key the press itself cannot be read, but a frame at all means the device is awake.
    // Without this a hard press gate would never open for a device whose key is stale.
    if (waiting_for_button_press_ && config_phase_ != ButtonConfigPhase::NONE && profile().press_gate_blocks_connect) {
      ESP_LOGD(TAG, "config: %s: frame without a readable event, taking it as the press",
               config_phase_to_str((uint8_t) config_phase_));
      release_config_gate_();
    }
    return;
  }
  if (!data.valid)
    return;

  // Provisioning gate: the device applies the BTHome passkey only after a physical press.
  if (prov_task_.on_bthome_data(data))
    return;

  if (waiting_for_button_press_ && data.has_button_event && data.button_event == static_cast<uint8_t>(ButtonEvent::PRESS)) {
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

  if (!data.has_button_event)
    return;

  if (!bthome_is_new_packet_id(has_last_packet_id_, last_packet_id_, data.packet_id))
    return;
  last_packet_id_ = data.packet_id;
  has_last_packet_id_ = true;
  last_event_ = data.button_event;

  if (data.button_event == static_cast<uint8_t>(ButtonEvent::NONE))
    return;

  if (!dispatches_per_button_events_()) {
    const uint8_t *m = this->peer_addr_;
    ESP_LOGD(TAG, "Button [%s] event: %s (0x%02X)",
             format_mac(m).c_str(),
             event_to_str(data.button_event), data.button_event);
  }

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
  cache.multiclick_speed = multiclick_task_.speed();
  cache.flags = 0;
  if (buzzer_task_.enabled())
    cache.flags |= CACHE_FLAG_BUZZER_ENABLED;
  if (beacon_task_.enabled())
    cache.flags |= CACHE_FLAG_BEACON_ENABLED;
  cache.max_clicks = device_info_task_.max_clicks();
  cache.status_byte = device_info_task_.status_byte();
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
    multiclick_task_.restore_speed(cache.multiclick_speed);
  buzzer_task_.restore((cache.flags & CACHE_FLAG_BUZZER_ENABLED) != 0);
  beacon_task_.restore((cache.flags & CACHE_FLAG_BEACON_ENABLED) != 0);
  device_info_task_.restore(cache.max_clicks, cache.status_byte);
}

void ShellyBluButton::restore_switch_entities_() {
  buzzer_task_.publish_state();
  beacon_task_.publish_state();
}

void ShellyBluButton::publish_cached_settings_() {
  multiclick_task_.publish_entities();
  device_info_task_.publish_max_clicks();
  restore_switch_entities_();
}

void ShellyBluButtonMulticlickSelect::control(const std::string &value) {
  if (!device_)
    return;

  for (uint8_t i = 0; i < 6; i++) {
    if (value == MULTICLICK_OPTIONS[i]) {
      device_->set_multiclick_speed(i);
      return;
    }
  }
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
