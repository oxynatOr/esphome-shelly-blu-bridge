#include "shelly_blu_button.h"
#include "common_format.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

bool ShellyBluButton::has_any_button_activity_(const BtHomeData &data) {
  if (data.button_event_count == 0)
    return false;
  const uint8_t limit = data.button_event_count > BtHomeData::MAX_BUTTON_EVENTS
                            ? BtHomeData::MAX_BUTTON_EVENTS
                            : data.button_event_count;
  for (uint8_t i = 0; i < limit; i++) {
    if (data.button_events[i] != 0x00)
      return true;
  }
  return false;
}

bool ShellyBluButton::consume_prov_gate_(const BtHomeData &data) {
  if (!waiting_for_provisioning_press_ || !has_any_button_activity_(data))
    return false;
  const ProvisioningGate &gate = *profile().gate;
  const uint32_t waited_ms = millis() - provisioning_wait_started_ms_;
  waiting_for_provisioning_press_ = false;
  this->cancel_timeout(gate.press_timer);
  this->cancel_timeout(gate.fallback_timer);
  ESP_LOGI(TAG, "announce: pairing: button_activity_detected wait_ms=%u", (unsigned) waited_ms);
  bridge_->request_connection(this);
  return true;
}

// The provisioning start of a model with a ProvisioningGate: delete the bond, ask the user to wake the
// device, connect on its first sign of life (or after a fallback).
void ShellyBluButton::start_gated_provisioning_() {
  const ProvisioningGate &gate = *profile().gate;
  if (prov_phase_ != ProvPhase::NONE) {
    const uint32_t waited_ms = millis() - provisioning_wait_started_ms_;
    ESP_LOGW(TAG, "prov: already in progress phase=%s waiting_for_press=%s elapsed_ms=%u",
             prov_phase_to_str((uint8_t) prov_phase_), waiting_for_provisioning_press_ ? "yes" : "no",
             (unsigned) waited_ms);
    return;
  }

  ESP_LOGD(TAG, "prov: requested passkey=%u", (unsigned) passkey_);

  bridge_->report_pairing_started();
  bridge_->delete_bond(peer_addr_);
  prov_phase_ = ProvPhase::BOND;
  waiting_for_provisioning_press_ = true;
  provisioning_wait_started_ms_ = millis();
  arm_prov_deadline_();
  announce_prov_step_(1, nullptr);
  announce_action_(gate.headline, gate.short_headline, gate.line1, gate.line2, PROV_PRESS_TIMEOUT_MS, /*step=*/1);
  publish_prov_status_("Waiting for button");
  // Nothing else covers the whole run on this model either.
  this->set_timeout("prov_watchdog", PROV_WATCHDOG_MS, [this]() {
    if (prov_phase_ == ProvPhase::NONE)
      return;
    waiting_for_provisioning_press_ = false;
    abort_provisioning_("the device stopped responding part-way through", "try again, closer to the bridge");
  });

  this->set_timeout(gate.press_timer, PROV_PRESS_TIMEOUT_MS, [this]() {
    if (!waiting_for_provisioning_press_ || prov_phase_ != ProvPhase::BOND)
      return;
    waiting_for_provisioning_press_ = false;
    abort_provisioning_("no button activity arrived in time",
                        "if the remote advertises encrypted-only, factory reset it first");
  });

  this->set_timeout(profile().gate->fallback_timer, 6000, [this]() {
    if (!waiting_for_provisioning_press_ || prov_phase_ != ProvPhase::BOND)
      return;

    // No readable button event showed up: on an already-encrypted remote the advertisements are
    // undecodable without the key, so connect anyway and let the bond decide. This is why these models
    // have no pairing-mode gate.
    ESP_LOGD(TAG, "prov: no parsable button activity, connecting anyway");
    action_done_("no readable button event — connecting anyway");

    // Diagnostic: did the scanner see the target MAC at all during the wait?
    // last_adv_seen_ms == 0    -> never seen since boot (device not advertising / out of range)
    // delta > 6000              -> seen earlier, but quiet during the last 6s wait
    // delta < 1000              -> actively advertising, connect failure is elsewhere
    const uint32_t last_seen = get_last_adv_seen_ms();
    const uint32_t since_adv = (last_seen == 0) ? 0xFFFFFFFFu : (millis() - last_seen);
    ESP_LOGD(TAG, "diag: last_adv_seen_ms_ago=%u addr_type=%u", (unsigned) since_adv, get_addr_type());

    waiting_for_provisioning_press_ = false;
    this->cancel_timeout(profile().gate->press_timer);
    bridge_->request_connection(this);
  });
}

void ShellyBluButton::start_provisioning() {
  if (profile().gate != nullptr) {
    start_gated_provisioning_();
    return;
  }
  if (prov_phase_ != ProvPhase::NONE) {
    ESP_LOGW(TAG, "config: provisioning already in progress phase=%s",
             prov_phase_to_str((uint8_t) prov_phase_));
    return;
  }
  bridge_->report_pairing_started();
  bridge_->delete_bond(peer_addr_);
  prov_phase_ = ProvPhase::BOND;
  waiting_for_prov_press_ = false;
  waiting_for_pairing_mode_ = false;
  saw_pairing_mode_ = false;
  read_key_attempts_ = 0;
  cancel_all_prov_timers_();

  // The user may have put the device into pairing mode first (global pair button, device first).
  // Then "hold the button" is stale advice: it is already done.
  const uint32_t seen_ms = pairing_mode_seen_ms_;
  const bool already_in_pairing_mode = seen_ms != 0 && (millis() - seen_ms) < PAIRING_MODE_FRESH_MS;

  // Nothing below has a timer that covers the whole run: each phase guards only itself, so
  // a bridge that never reconnects would leave prov_phase_ set forever. This is the net.
  prov_deadline_ms_ = millis() + PROV_WATCHDOG_MS;
  this->set_timeout("prov_watchdog", PROV_WATCHDOG_MS, [this]() {
    if (prov_phase_ == ProvPhase::NONE)
      return;
    // After the passkey write the device only sends while its button is pressed. Silence then
    // means nobody pressed it, not that the device is out of range.
    if (prov_phase_ == ProvPhase::WRITE_PASSKEY || prov_phase_ == ProvPhase::READ_KEY) {
      abort_provisioning_("no button press arrived, and the device sends only while you press it",
                          "pair again and press the button when asked; if the passkey was already "
                          "written and it keeps failing, factory reset the device first");
      return;
    }
    abort_provisioning_("the device stopped responding part-way through",
                        "try again, closer to the bridge");
  });

  if (!prov_requires_pairing_mode_()) {
    // Models that bond without a pairing mode start at the bond itself.
    announce_prov_step_(1, nullptr);
    if (already_in_pairing_mode) {
      publish_prov_status_("Bonding");
    } else {
      announce_provisioning_instructions_();
      publish_prov_status_("Waiting for button");
    }
    bridge_->request_connection(this);
    return;
  }

  // Connecting now would be answered with an immediate status 19 disconnect, so wait for
  // the pairing-mode flag first; on_shelly_adv_flags() connects once it shows up.
  waiting_for_pairing_mode_ = true;
  pairing_mode_wait_started_ms_ = millis();
  announce_prov_step_(1, nullptr);
  if (already_in_pairing_mode) {
    // The flag was seen moments ago. Waiting for the next flagged advertisement would stall on
    // devices that send it only briefly (SBHT-203C: 2 of 106 frames), so connect right away,
    // exactly as on_shelly_adv_flags() would have.
    waiting_for_pairing_mode_ = false;
    announce_prov_step_(2, "pairing mode already active, bonding");
    publish_prov_status_("Bonding");
    bridge_->request_connection(this);
    return;
  }
  announce_provisioning_instructions_();
  publish_prov_status_("Hold the button");

  this->set_timeout("prov_pairing_mode_timeout", PROV_PAIRING_MODE_TIMEOUT_MS, [this]() {
    if (!waiting_for_pairing_mode_)
      return;
    // Distinguishing these two matters: one means "hold it longer", the other means the
    // device never reached us at all and holding will not help.
    if (saw_shelly_mfg_data_) {
      abort_provisioning_("the device never entered pairing mode",
                          "hold its button until pairing mode starts, then try again");
    } else {
      abort_provisioning_("no advertisement from this device was received at all",
                          "check the MAC address and move the device closer to the bridge");
    }
  });
}

void ShellyBluButton::cancel_pairing_mode_wait_() {
  waiting_for_pairing_mode_ = false;
  this->cancel_timeout("prov_pairing_mode_timeout");
}

void ShellyBluButton::on_shelly_adv_flags(uint16_t flags) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluButton::on_shelly_adv_flags");
  saw_shelly_mfg_data_ = true;
  const bool pairing_mode = (flags & SHELLY_ADV_FLAG_PAIRING_MODE) != 0;
  if (pairing_mode)
    pairing_mode_seen_ms_ = millis();
  if (pairing_mode != saw_pairing_mode_) {
    saw_pairing_mode_ = pairing_mode;
    ESP_LOGD(TAG, "state: adv_pairing_mode=%s flags=0x%04X", pairing_mode ? "yes" : "no",
             flags);
  }
  if (!pairing_mode || !waiting_for_pairing_mode_)
    return;

  const uint32_t waited_ms = millis() - pairing_mode_wait_started_ms_;
  cancel_pairing_mode_wait_();
  cancel_action_reminder_();
  ESP_LOGD(TAG, "prov: pairing_mode detected wait_ms=%u", (unsigned) waited_ms);
  announce_prov_step_(2, "pairing mode detected, bonding");
  publish_prov_status_("Bonding");
  bridge_->request_connection(this);
}

void ShellyBluButton::announce_provisioning_instructions_() {
  // The button family enters pairing mode on a long hold. Models that differ (the Door/
  // Window holds for less, the RC ZB wants four presses) override this.
  announce_action_("HOLD THE BUTTON ON THE DEVICE NOW", "HOLD THE BUTTON",
                   "hold it ~10s, until the device enters pairing mode",
                   "the bridge notices by itself and carries on", PROV_PAIRING_MODE_TIMEOUT_MS,
                   /*step=*/1);
}

void ShellyBluButton::save_key_to_flash_() {
  pref_.save(&encryption_key_);
  ESP_LOGD(TAG, "state: encryption_key_saved_to_flash=true");
}

// The one place that writes a stored key to the log on request, without a connection to the device.
// The key is printed in full, so it lands in every log sink: the block says so.
void ShellyBluButton::log_encryption_key() {
  const std::string mac = format_mac(peer_addr_);
  if (!has_encryption_key_) {
    ESP_LOGW(TAG, "bindkey: %s has no encryption key stored (it runs unencrypted, or was not paired by this bridge)",
             mac.c_str());
    return;
  }
  const uint8_t *k = encryption_key_;
  ESP_LOGW(TAG, "%s", "==================================================");
  ESP_LOGW(TAG, "   BINDKEY of %s (%s)", mac.c_str(), key_from_flash_ ? "stored in flash" : "from the YAML");
  ESP_LOGW(TAG, "   encryption_key: \"%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X\"",
           k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8], k[9], k[10], k[11], k[12], k[13], k[14], k[15]);
  ESP_LOGW(TAG, "   treat it like a password: do not post this log");
  ESP_LOGW(TAG, "%s", "==================================================");
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
