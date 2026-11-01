#include "shelly_blu_button.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

void ShellyBluButton::start_provisioning() {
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
    publish_prov_status_("Pairing mode seen");
  } else {
    announce_provisioning_instructions_();
    publish_prov_status_("Hold the button");
  }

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

}  // namespace shelly_blu_bridge
}  // namespace esphome
