#include "shelly_blu_button_tough.h"

#include "esphome/core/log.h"
#include "esp_random.h"

namespace esphome {
namespace shelly_blu_button_tough {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_btn_tough";

const uint8_t ShellyBluButtonTough::UUID_BUZZER_LEVEL_LE_[16] = {
    0x14, 0x8e, 0x73, 0xe7, 0xc1, 0x1b, 0x86, 0xad,
    0x4e, 0x48, 0x80, 0x76, 0x35, 0xbf, 0x78, 0xdd};

bool ShellyBluButtonTough::needs_connection() const {
  return tough_op_ != ToughOp::NONE || ShellyBluButton::needs_connection();
}

bool ShellyBluButtonTough::needs_encryption() const {
  if (tough_op_ != ToughOp::NONE)
    return false;

  const auto config_phase = get_config_phase_();
  if (config_phase == ButtonConfigPhase::MULTICLICK ||
      config_phase == ButtonConfigPhase::BUZZER ||
      config_phase == ButtonConfigPhase::BEACON ||
      config_phase == ButtonConfigPhase::LOCATE ||
      config_phase == ButtonConfigPhase::SYNC_TIME) {
    return true;
  }

  // Tough provisioning uses encrypted GATT in phases 1-3, reconnect for phase 6,
  // and final key read after key rotation.
  if (get_prov_phase_() == ProvPhase::BOND ||
      get_prov_phase_() == ProvPhase::WRITE_PASSKEY ||
      get_prov_phase_() == ProvPhase::READ_KEY ||
      (dynamic_key_rotation_enabled_ &&
       (get_prov_phase_() == ProvPhase::RECONNECT || get_prov_phase_() == ProvPhase::READ_KEY_FINAL)))
    return true;
  return ShellyBluButton::needs_encryption();
}

uint32_t ShellyBluButtonTough::get_ble_passkey() const {
  const uint32_t override_pk = this->get_ble_passkey_override_();
  if (override_pk != 0)
    return override_pk;
  // Behind the explicit override but ahead of the strategy below: once provisioning has
  // run, the device expects the passkey it was given, whichever attempt we are on.
  const uint32_t remembered = this->get_remembered_passkey_();
  if (remembered != 0)
    return remembered;
  // Tough devices: Just Works first, then MITM with configured passkey, then legacy fallback.
  // If a peer unexpectedly requests passkey during the nominal Just Works attempt,
  // use the configured passkey instead of the old static value.
  if (pair_attempt_ == PairAttempt::JUST_WORKS)
    return this->get_passkey_();
  if (pair_attempt_ == PairAttempt::MITM_CONFIGURED)
    return this->get_passkey_();
  if (pair_attempt_ == PairAttempt::MITM_LEGACY)
    return mitm_legacy_passkey_;
  return this->get_passkey_();
}

void ShellyBluButtonTough::start_provisioning() {
  pair_attempt_ = PairAttempt::JUST_WORKS;
  expected_disconnect_cause_ = ExpectedDisconnectCause::BOND_ATTEMPT;
  key_rotation_passkey_1_ = 0;
  key_rotation_passkey_2_ = 0;
  dynamic_passkey_retry_count_ = 0;
  ESP_LOGD(TAG, "prov: strategy=just_works_first fallback_configured=%06u fallback_legacy=%06u",
           (unsigned) this->get_passkey_(), (unsigned) mitm_legacy_passkey_);
  ShellyBluButton::start_provisioning();
}

void ShellyBluButtonTough::on_connected() {
  if (this->get_bridge()->get_negotiated_mtu() != 247 && this->get_bridge()->get_negotiated_mtu() != 23) {
    ESP_LOGW(TAG, "Unexpected MTU=%u (spec target: 247)", this->get_bridge()->get_negotiated_mtu());
  }

  if (tough_op_ == ToughOp::BUZZER_LEVEL_WRITE) {
    handle_buzzer_level_write_();
    return;
  }

  if (get_prov_phase_() == ProvPhase::RECONNECT) {
    set_prov_phase_(ProvPhase::KEY_ROTATION_2);
    dynamic_passkey_retry_count_ = 0;
    key_rotation_passkey_2_ = random_passkey_(key_rotation_passkey_1_);
    ESP_LOGI(TAG, "prov: key rotation phase 2");
    ESP_LOGV(TAG, "prov: key rotation phase 2 passkey=%06u", (unsigned) key_rotation_passkey_2_);
    write_dynamic_passkey_(key_rotation_passkey_2_);
    return;
  }

  if (get_prov_phase_() == ProvPhase::READ_KEY_FINAL) {
    this->read_final_key_();
    return;
  }

  // READ_KEY too: the base reads the key, retries while it is still zero, and asks continue_after_key().
  ShellyBluButton::on_connected();
}

uint32_t ShellyBluButtonTough::random_passkey_(uint32_t current) {
  uint32_t passkey;
  do {
    passkey = 1 + ::esp_random() % 999999;
  } while (passkey == current);
  return passkey;
}

bool ShellyBluButtonTough::continue_after_key(const uint8_t *key16) {
  if (!dynamic_key_rotation_enabled_)
    return false;  // stable mode: this key is the final one
  this->store_key(key16);
  // A key means the configured passkey is active. Kept now, in case the rotation stops before its first write.
  this->remember_passkey_(this->get_passkey_());
  ESP_LOGD(TAG, "prov: intermediate key read, rotating");
  // The step after the key read: the key read is step prov_step_total_() - 3 with the rotation on.
  this->announce_prov_step_(prov_step_total_() - 2, "rotating the key");

  set_prov_phase_(ProvPhase::KEY_ROTATION_1);
  dynamic_passkey_retry_count_ = 0;
  final_read_attempts_ = 0;
  key_rotation_passkey_1_ = random_passkey_(this->get_passkey_());
  ESP_LOGI(TAG, "prov: key rotation phase 1");
  ESP_LOGV(TAG, "prov: key rotation phase 1 passkey=%06u", (unsigned) key_rotation_passkey_1_);
  // Start on next tick to avoid overlap with previous gatt_read_char discovery EDONE callback.
  this->set_timeout("tough_key_rotation_1_write", 50, [this]() {
    write_dynamic_passkey_(key_rotation_passkey_1_);
  });
  return true;
}

void ShellyBluButtonTough::read_final_key_() {
  final_read_attempts_++;
  ESP_LOGD(TAG, "prov: read_key_final start attempt=%u/%u", final_read_attempts_, PROV_KEY_MAX_ATTEMPTS);
  this->get_bridge()->gatt_read_char(UUID_ENC_KEY_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
    if (!ok || data == nullptr || len != 16) {
      ESP_LOGW(TAG, "prov: final read_key failed ok=%d len=%d", ok, len);
      this->abort_provisioning_("the rotated encryption key could not be read back",
                                "the stored key may already be stale — provision again");
    } else if (!is_zero_key(data)) {
      this->store_key(data);
      // The device expects the last random passkey now, not the one from the YAML.
      this->finish_provisioning_(key_rotation_passkey_2_);
      if (this->get_ble_passkey_override_() != 0) {
        ESP_LOGW(TAG, "hint: ble_passkey in the YAML no longer fits this device: the rotation gave it a new one, which "
                      "is stored in flash. Remove ble_passkey, or the next pairing uses the old one");
      }
    } else if (final_read_attempts_ < PROV_KEY_MAX_ATTEMPTS) {
      // Not generated yet, the device is still busy with its reboot: drop the link and read again.
      ESP_LOGI(TAG, "prov: final read_key: key_still_zero retry_in_s=%u attempt=%u/%u",
               (unsigned) (PROV_KEY_RETRY_MS / 1000), final_read_attempts_, PROV_KEY_MAX_ATTEMPTS);
      schedule_reconnect_(PROV_KEY_RETRY_MS);
    } else {
      this->abort_provisioning_("the device gave no key after the rotation, it is still unencrypted",
                                "provision it again");
    }
    this->get_bridge()->disconnect();
  });
}

bool ShellyBluButtonTough::on_status_19_disconnect() {
  const auto phase = get_prov_phase_();
  if (phase == ProvPhase::BOND) {
    expected_disconnect_cause_ = ExpectedDisconnectCause::BOND_ATTEMPT;
    ESP_LOGI(TAG, "Status 19 during pairing attempt (treated as expected auth disconnect)");
    return true;
  }
  if (phase == ProvPhase::KEY_ROTATION_1) {
    expected_disconnect_cause_ = ExpectedDisconnectCause::KEY_ROTATION;
    ESP_LOGI(TAG, "Status 19 during key rotation phase 1 (expected)");
    this->remember_passkey_(key_rotation_passkey_1_);  // the reboot applies it, acknowledged or not
    schedule_reconnect_(2500);
    return true;
  }
  if (phase == ProvPhase::KEY_ROTATION_2) {
    expected_disconnect_cause_ = ExpectedDisconnectCause::KEY_ROTATION;
    ESP_LOGI(TAG, "Status 19 during key rotation phase 2 (expected)");
    this->remember_passkey_(key_rotation_passkey_2_);
    set_prov_phase_(ProvPhase::READ_KEY_FINAL);
    schedule_reconnect_(2500);
    return true;
  }
  // Factory reset (and any other base config phase) is handled by the base class.
  return ShellyBluButton::on_status_19_disconnect();
}

void ShellyBluButtonTough::on_disconnected() {
  if (expected_disconnect_cause_ == ExpectedDisconnectCause::KEY_ROTATION &&
      (get_prov_phase_() == ProvPhase::KEY_ROTATION_1 || get_prov_phase_() == ProvPhase::KEY_ROTATION_2 ||
       get_prov_phase_() == ProvPhase::RECONNECT || get_prov_phase_() == ProvPhase::READ_KEY_FINAL)) {
    expected_disconnect_cause_ = ExpectedDisconnectCause::NONE;
    ShellyBluButton::on_disconnected();
    return;
  }

  // The device reboots to apply the passkey it was just given. It announces that with a status 19 disconnect
  // (handled above), but it can also just go silent, and the link then ends with a supervision timeout (reason 8):
  // seen on hardware, and the run used to stand still in KEY_ROTATION_1 until the watchdog. Either way the device
  // is rebooting: carry on with the reconnect.
  if (get_prov_phase_() == ProvPhase::KEY_ROTATION_1 || get_prov_phase_() == ProvPhase::KEY_ROTATION_2) {
    ESP_LOGI(TAG, "prov: link lost during key rotation phase %d without status 19 (device rebooting), reconnecting",
             get_prov_phase_() == ProvPhase::KEY_ROTATION_1 ? 1 : 2);
    expected_disconnect_cause_ = ExpectedDisconnectCause::NONE;
    if (get_prov_phase_() == ProvPhase::KEY_ROTATION_2)
      set_prov_phase_(ProvPhase::READ_KEY_FINAL);
    schedule_reconnect_(2500);  // moves phase 1 on to RECONNECT
    ShellyBluButton::on_disconnected();
    return;
  }

  // Still waiting for the pairing flag: this disconnect is not a refused bond.
  if (get_prov_phase_() == ProvPhase::BOND && prov_gate_active_()) {
    expected_disconnect_cause_ = ExpectedDisconnectCause::NONE;
    ShellyBluButton::on_disconnected();
    return;
  }

  if (get_prov_phase_() == ProvPhase::BOND && pair_attempt_ == PairAttempt::JUST_WORKS) {
    pair_attempt_ = PairAttempt::MITM_CONFIGURED;
    expected_disconnect_cause_ = ExpectedDisconnectCause::BOND_ATTEMPT;
    ESP_LOGW(TAG, "prov: just works refused, retrying with configured passkey %06u",
                  (unsigned) this->get_passkey_());
    this->get_bridge()->delete_bond(this->get_mac());
    schedule_pair_fallback_retry_("MITM");
    return;
  }

  if (get_prov_phase_() == ProvPhase::BOND && pair_attempt_ == PairAttempt::MITM_CONFIGURED) {
    pair_attempt_ = PairAttempt::MITM_LEGACY;
    expected_disconnect_cause_ = ExpectedDisconnectCause::BOND_ATTEMPT;
    ESP_LOGW(TAG, "prov: configured passkey refused, retrying with legacy passkey %06u",
                  (unsigned) mitm_legacy_passkey_);
    this->get_bridge()->delete_bond(this->get_mac());
    schedule_pair_fallback_retry_("legacy MITM");
    return;
  }

  if (get_prov_phase_() == ProvPhase::BOND && pair_attempt_ == PairAttempt::MITM_LEGACY) {
    expected_disconnect_cause_ = ExpectedDisconnectCause::NONE;
    this->abort_provisioning_("every pairing method was refused by the device",
                              "hold its button until pairing mode starts, then try again");
    return;
  }

  if (tough_op_ != ToughOp::NONE) {
    // The link went down before the write was answered.
    this->finish_buzzer_level_(false);
  }

  expected_disconnect_cause_ = ExpectedDisconnectCause::NONE;

  ShellyBluButton::on_disconnected();
}

void ShellyBluButtonTough::schedule_pair_fallback_retry_(const char *label) {
  // Avoid reconnect race while bridge exits ERROR/disconnect callback path.
  this->set_timeout("tough_pair_fallback_retry", 300, [this, label]() {
    auto *bridge = this->get_bridge();
    auto state = bridge->get_state();
    if (state == BridgeState::IDLE || state == BridgeState::SCANNING) {
      ESP_LOGI(TAG, "Pair fallback retry: requesting %s connection now", label);
      bridge->request_connection(this);
    } else {
      ESP_LOGD(TAG, "Pair fallback retry deferred (bridge state=%s)", bridge_state_to_str(state));
      this->set_timeout("tough_pair_fallback_retry", 300, [this]() {
        this->get_bridge()->request_connection(this);
      });
    }
  });
}

void ShellyBluButtonTough::write_dynamic_passkey_(uint32_t passkey) {
  uint8_t data[4] = {
      static_cast<uint8_t>(passkey & 0xFF),
      static_cast<uint8_t>((passkey >> 8) & 0xFF),
      static_cast<uint8_t>((passkey >> 16) & 0xFF),
      static_cast<uint8_t>((passkey >> 24) & 0xFF),
  };

  this->get_bridge()->gatt_write_char(UUID_PASSKEY_LE, data, 4, [this, passkey](bool ok) {
    if (ok) {
      ESP_LOGD(TAG, "prov: dynamic passkey %06u written, expecting a status 19 disconnect",
               (unsigned) passkey);
      dynamic_passkey_retry_count_ = 0;
      // At once, not only at the end of the run: if the run stops here, the device already has this passkey, and
      // without it a lost bond could only be repaired with a factory reset.
      this->remember_passkey_(passkey);
    } else {
      if (dynamic_passkey_retry_count_ < 4) {
        dynamic_passkey_retry_count_++;
        const uint32_t retry_delay_ms = 60u * dynamic_passkey_retry_count_;
        ESP_LOGW(TAG, "prov: dynamic passkey write failed, retry %u in %u ms",
                 (unsigned) dynamic_passkey_retry_count_, (unsigned) retry_delay_ms);
        this->set_timeout("tough_dynamic_passkey_retry", retry_delay_ms, [this, passkey]() {
          write_dynamic_passkey_(passkey);
        });
      } else {
        dynamic_passkey_retry_count_ = 0;
        this->abort_provisioning_("the device would not accept the rotated passkey",
                                  "try again; the passkey the device has now is stored");
        this->get_bridge()->disconnect();
      }
    }
  });
}

void ShellyBluButtonTough::schedule_reconnect_(uint32_t delay_ms) {
  if (get_prov_phase_() == ProvPhase::KEY_ROTATION_1)
    set_prov_phase_(ProvPhase::RECONNECT);
  this->set_timeout("tough_key_rotation_reconnect", delay_ms, [this]() {
    ESP_LOGI(TAG, "Reconnecting after key rotation");
    this->get_bridge()->request_connection(this);
  });
}

void ShellyBluButtonTough::cycle_buzzer_level() {
  set_buzzer_level((buzzer_level_ + 1) % 4);
}

void ShellyBluButtonTough::set_buzzer_level(uint8_t level) {
  if (level > 3)
    return;
  if (tough_op_ != ToughOp::NONE || get_prov_phase_() != ProvPhase::NONE)
    return;
  buzzer_level_ = level;
  tough_op_ = ToughOp::BUZZER_LEVEL_WRITE;
  // The announcements are queued by pointer, so the level text is a constant.
  static const char *const LEVEL_TEXT[4] = {"buzzer level 0 of 3", "buzzer level 1 of 3", "buzzer level 2 of 3",
                                            "buzzer level 3 of 3"};
  ESP_LOGI(TAG, "announce: buzzer_level: requested level=%u", (unsigned) level);
  announce_notice_("SETTING THE BUZZER LEVEL", "the bridge connects now, this can take a few seconds",
                   LEVEL_TEXT[level]);
  publish_prov_status_("Setting buzzer level");
  this->get_bridge()->request_connection(this);
}

void ShellyBluButtonTough::handle_buzzer_level_write_() {
  const uint8_t data[1] = {buzzer_level_};
  this->get_bridge()->gatt_write_char(UUID_BUZZER_LEVEL_LE_, data, 1, [this](bool ok) {
    this->finish_buzzer_level_(ok);
    this->get_bridge()->disconnect();
  });
}

void ShellyBluButtonTough::finish_buzzer_level_(bool ok) {
  tough_op_ = ToughOp::NONE;
  // Runs in the BLE task or the loop: the lines and the status entity go through the main loop.
  this->defer([this, ok]() {
    if (ok)
      ESP_LOGI(TAG, "announce: buzzer_level: success level=%u", (unsigned) buzzer_level_);
    else
      ESP_LOGE(TAG, "announce: buzzer_level: failed reason=write_failed");
    this->publish_prov_status_("Idle");
  });
}

void ShellyBluButtonTough::on_connect_failed() {
  if (tough_op_ != ToughOp::NONE) {
    this->finish_buzzer_level_(false);
    return;
  }
  ShellyBluButton::on_connect_failed();
}

}  // namespace shelly_blu_button_tough
}  // namespace esphome
