#include "shelly_blu_provisioning_task.h"
#include "common_format.h"
#include "esphome/core/log.h"

#include <cstring>

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

const char *prov_phase_to_str(uint8_t phase) {
  switch (phase) {
    case 0:  return "idle";
    case 1:  return "bond";
    case 2:  return "write_passkey";
    case 3:  return "read_key";
    case 4:  return "key_rotation_1";
    case 5:  return "reconnect";
    case 6:  return "key_rotation_2";
    case 7:  return "read_key_final";
    default: return "unknown";
  }
}

// "waiting for AA:BB:CC:00:20:01": which device this run is about. With several devices of one model the wrong
// button is an easy mistake, and the step line is the only place that names the MAC. The announcement is queued by
// pointer, so the text lives in the task.
const char *ProvisioningTask::target_text_() {
  snprintf(this->target_text_buf_, sizeof(this->target_text_buf_), "device %s", format_mac(this->host_.mac()).c_str());
  return this->target_text_buf_;
}

bool ProvisioningTask::has_any_button_activity_(const BtHomeData &data) {
  if (data.button_event_count == 0)
    return false;
  const uint8_t limit = data.button_event_count > BtHomeData::MAX_BUTTON_EVENTS ? BtHomeData::MAX_BUTTON_EVENTS
                                                                                 : data.button_event_count;
  for (uint8_t i = 0; i < limit; i++) {
    if (data.button_events[i] != 0x00)
      return true;
  }
  return false;
}

bool ProvisioningTask::consume_gate(const BtHomeData &data) {
  if (!this->waiting_for_gate_ || !has_any_button_activity_(data))
    return false;
  const ProvisioningGate &gate = *this->host_.profile().gate;
  const uint32_t waited_ms = millis() - this->gate_wait_started_ms_;
  this->waiting_for_gate_ = false;
  this->th_.task_cancel_timeout(gate.press_timer);
  this->th_.task_cancel_timeout(gate.fallback_timer);
  ESP_LOGI(TAG, "announce: pairing: button_activity_detected wait_ms=%u", (unsigned) waited_ms);
  this->th_.link().request_connection(this->host_.device());
  return true;
}

// The provisioning start of a model with a ProvisioningGate: delete the bond, ask the user to wake the
// device, connect on its first sign of life (or after a fallback).
void ProvisioningTask::start_gated_() {
  const ProvisioningGate &gate = *this->host_.profile().gate;
  if (this->phase_ != ProvPhase::NONE) {
    const uint32_t waited_ms = millis() - this->gate_wait_started_ms_;
    ESP_LOGW(TAG, "prov: already in progress phase=%s waiting_for_press=%s elapsed_ms=%u",
             prov_phase_to_str((uint8_t) this->phase_), this->waiting_for_gate_ ? "yes" : "no",
             (unsigned) waited_ms);
    return;
  }

  ESP_LOGD(TAG, "prov: requested passkey=%u", (unsigned) this->host_.passkey());

  this->th_.link().report_pairing_started();
  this->th_.link().delete_bond(this->host_.mac());
  this->phase_ = ProvPhase::BOND;
  this->bond_retried_ = false;
  this->waiting_for_gate_ = true;
  this->gate_wait_started_ms_ = millis();
  this->arm_deadline();
  this->host_.announce_step(1, this->target_text_());
  this->host_.announce_action(gate.headline, gate.short_headline, gate.line1, gate.line2, PROV_PRESS_TIMEOUT_MS,
                              /*step=*/1);
  this->host_.publish_status("Waiting for button");
  // Nothing else covers the whole run on this model either.
  this->th_.task_set_timeout("prov_watchdog", PROV_WATCHDOG_MS, [this]() {
    if (this->phase_ == ProvPhase::NONE)
      return;
    this->waiting_for_gate_ = false;
    this->abort("the device stopped responding part-way through", "try again, closer to the bridge");
  });

  this->th_.task_set_timeout(gate.press_timer, PROV_PRESS_TIMEOUT_MS, [this]() {
    if (!this->waiting_for_gate_ || this->phase_ != ProvPhase::BOND)
      return;
    this->waiting_for_gate_ = false;
    this->abort("no button activity arrived in time",
                "if the remote advertises encrypted-only, factory reset it first");
  });

  this->th_.task_set_timeout(gate.fallback_timer, 6000, [this]() {
    if (!this->waiting_for_gate_ || this->phase_ != ProvPhase::BOND)
      return;

    // No readable button event showed up: on an already-encrypted remote the advertisements are
    // undecodable without the key, so connect anyway and let the bond decide. This is why these models
    // have no pairing-mode gate.
    ESP_LOGD(TAG, "prov: no parsable button activity, connecting anyway");
    this->host_.action_done("no readable button event — connecting anyway");

    // Diagnostic: did the scanner see the target MAC at all during the wait?
    // last_adv_seen_ms == 0    -> never seen since boot (device not advertising / out of range)
    // delta > 6000              -> seen earlier, but quiet during the last 6s wait
    // delta < 1000              -> actively advertising, connect failure is elsewhere
    const uint32_t last_seen = this->host_.last_adv_seen_ms();
    const uint32_t since_adv = (last_seen == 0) ? 0xFFFFFFFFu : (millis() - last_seen);
    ESP_LOGD(TAG, "diag: last_adv_seen_ms_ago=%u addr_type=%u", (unsigned) since_adv, this->host_.addr_type());

    this->waiting_for_gate_ = false;
    this->th_.task_cancel_timeout(this->host_.profile().gate->press_timer);
    this->th_.link().request_connection(this->host_.device());
  });
}

void ProvisioningTask::start() {
  if (this->host_.profile().gate != nullptr) {
    this->start_gated_();
    return;
  }
  if (this->phase_ != ProvPhase::NONE) {
    ESP_LOGW(TAG, "config: provisioning already in progress phase=%s", prov_phase_to_str((uint8_t) this->phase_));
    return;
  }
  const ProvisioningProfile &profile = this->host_.profile();
  this->th_.link().report_pairing_started();
  this->th_.link().delete_bond(this->host_.mac());
  this->phase_ = ProvPhase::BOND;
  this->waiting_for_press_ = false;
  this->waiting_for_pairing_mode_ = false;
  this->bond_retried_ = false;
  this->read_key_attempts_ = 0;
  this->cancel_all_timers();

  // The user may have put the device into pairing mode first (global pair button, device first).
  // Then "hold the button" is stale advice: it is already done.
  const uint32_t seen_ms = this->pairing_mode_seen_ms_;
  const bool already_in_pairing_mode = seen_ms != 0 && (millis() - seen_ms) < PAIRING_MODE_FRESH_MS;
  // The flag seen a moment ago counts for the failure analysis too (it used to be forgotten here, so a refused
  // bond was reported as "not in pairing mode" although the device had just advertised it).
  this->saw_pairing_mode_ = already_in_pairing_mode;

  // Nothing below has a timer that covers the whole run: each phase guards only itself, so
  // a bridge that never reconnects would leave the phase set forever. This is the net.
  this->arm_deadline();
  this->th_.task_set_timeout("prov_watchdog", PROV_WATCHDOG_MS, [this]() {
    if (this->phase_ == ProvPhase::NONE)
      return;
    // After the passkey write the device only sends while its button is pressed. Silence then
    // means nobody pressed it, not that the device is out of range.
    if (this->phase_ == ProvPhase::WRITE_PASSKEY || this->phase_ == ProvPhase::READ_KEY) {
      this->abort("no button press arrived, and the device sends only while you press it",
                  "pair again and press the button when asked; if the passkey was already "
                  "written and it keeps failing, factory reset the device first");
      return;
    }
    this->abort("the device stopped responding part-way through", "try again, closer to the bridge");
  });

  if (!profile.requires_pairing_mode) {
    // Models that bond without a pairing mode start at the bond itself.
    this->host_.announce_step(1, this->target_text_());
    if (already_in_pairing_mode) {
      this->host_.publish_status("Bonding");
    } else {
      this->host_.announce_instructions();
      this->host_.publish_status("Waiting for button");
    }
    this->th_.link().request_connection(this->host_.device());
    return;
  }

  // Connecting now would be answered with an immediate status 19 disconnect, so wait for
  // the pairing-mode flag first; on_shelly_adv_flags() connects once it shows up.
  this->waiting_for_pairing_mode_ = true;
  this->pairing_mode_wait_started_ms_ = millis();
  this->host_.announce_step(1, this->target_text_());
  if (already_in_pairing_mode) {
    // The flag was seen moments ago. Waiting for the next flagged advertisement would stall on
    // devices that send it only briefly (SBHT-203C: 2 of 106 frames), so connect right away,
    // exactly as on_shelly_adv_flags() would have.
    this->waiting_for_pairing_mode_ = false;
    this->host_.announce_step(2, "pairing mode already active, bonding");
    this->host_.publish_status("Bonding");
    this->th_.link().request_connection(this->host_.device());
    return;
  }
  this->host_.announce_instructions();
  this->host_.publish_status("Put the device into pairing mode");

  this->th_.task_set_timeout("prov_pairing_mode_timeout", PROV_PAIRING_MODE_TIMEOUT_MS, [this]() {
    if (!this->waiting_for_pairing_mode_)
      return;
    // Distinguishing these two matters: one means "hold it longer", the other means the
    // device never reached us at all and holding will not help.
    if (this->saw_mfg_data_) {
      this->abort("the device never entered pairing mode", this->host_.pairing_mode_hint());
    } else {
      this->abort("no advertisement from this device was received at all",
                  "check the MAC address and move the device closer to the bridge");
    }
  });
}

void ProvisioningTask::cancel_pairing_mode_wait() {
  this->waiting_for_pairing_mode_ = false;
  this->th_.task_cancel_timeout("prov_pairing_mode_timeout");
}

void ProvisioningTask::on_shelly_adv_flags(uint16_t flags) {
  this->saw_mfg_data_ = true;
  const bool pairing_mode = (flags & SHELLY_ADV_FLAG_PAIRING_MODE) != 0;
  if (pairing_mode)
    this->pairing_mode_seen_ms_ = millis();
  if (pairing_mode != this->saw_pairing_mode_) {
    this->saw_pairing_mode_ = pairing_mode;
    ESP_LOGD(TAG, "state: adv_pairing_mode=%s flags=0x%04X device=%s", pairing_mode ? "yes" : "no", flags,
             format_mac(this->host_.mac()).c_str());
  }
  // A model with a gate (RC Button 4, RC ZB) is released by the first sign of life; the pairing flag is the
  // clearest one there is, and the device is connectable right now. Waiting for a readable button event instead
  // meant the fallback connected seconds later, when the device had stopped accepting connections.
  if (pairing_mode && this->waiting_for_gate_ && this->phase_ == ProvPhase::BOND) {
    const ProvisioningGate &gate = *this->host_.profile().gate;
    const uint32_t waited_ms = millis() - this->gate_wait_started_ms_;
    this->waiting_for_gate_ = false;
    this->th_.task_cancel_timeout(gate.press_timer);
    this->th_.task_cancel_timeout(gate.fallback_timer);
    this->host_.cancel_action_reminder();
    ESP_LOGD(TAG, "prov: pairing_mode detected at the gate wait_ms=%u", (unsigned) waited_ms);
    this->host_.announce_step(2, "pairing mode detected, bonding");
    this->host_.publish_status("Bonding");
    this->th_.link().request_connection(this->host_.device());
    return;
  }
  if (!pairing_mode || !this->waiting_for_pairing_mode_)
    return;

  const uint32_t waited_ms = millis() - this->pairing_mode_wait_started_ms_;
  this->cancel_pairing_mode_wait();
  this->host_.cancel_action_reminder();
  ESP_LOGD(TAG, "prov: pairing_mode detected wait_ms=%u", (unsigned) waited_ms);
  this->host_.announce_step(2, "pairing mode detected, bonding");
  this->host_.publish_status("Bonding");
  this->th_.link().request_connection(this->host_.device());
}

// Provisioning gate: the device applies the BTHome passkey only after a physical press. Any button event
// counts: the device reports the press through BTHome, which is the only signal we get while staying passive.
bool ProvisioningTask::on_bthome_data(const BtHomeData &data) {
  if (!this->waiting_for_press_ || !data.has_button_event)
    return false;
  const uint32_t waited_ms = millis() - this->press_wait_started_ms_;
  this->waiting_for_press_ = false;
  this->th_.task_cancel_timeout("prov_press_timeout");
  this->host_.cancel_action_reminder();
  ESP_LOGD(TAG, "prov: press detected wait_ms=%u", (unsigned) waited_ms);
  this->host_.announce_step(this->host_.profile().requires_pairing_mode ? 4 : 3, "press seen, writing the passkey");
  this->host_.publish_status("Writing passkey");
  this->th_.link().request_connection(this->host_.device());
  return true;
}

// The key read must not fire before the device has rebooted. Early reconnects are suppressed
// via the timestamp; when the wait is over the user is asked for a press right away.
//
// A device that sends only while its button is pressed (Button1, Button Tough 1, ...) cannot be
// reached by a blind connect: the attempt runs into its 10 s timeout unless a press happens to
// fall inside it, and the bridge sits in an error state meanwhile. For those, wait for the
// advertisement the press causes: needs_connection() is true by then, so the scan callback
// connects at once. Models that must be kicked (kick_read_key_connect) get a timer-driven attempt.
void ProvisioningTask::schedule_read_key(uint32_t delay_ms) {
  this->read_key_not_before_ms_ = millis() + delay_ms;
  this->th_.task_set_timeout("prov_read_key_retry", delay_ms, [this]() {
    this->read_key_not_before_ms_ = 0;
    if (this->phase_ != ProvPhase::READ_KEY)
      return;
    const ProvisioningProfile &profile = this->host_.profile();
    const bool kick = profile.kick_read_key_connect;
    this->host_.announce_action("PRESS THE BUTTON ONCE", "PRESS THE BUTTON", "the device sends only while you press it",
                                kick ? "if the bridge has not read the key within a few seconds"
                                     : "the bridge then reads the new key",
                                this->time_left_ms(),
                                /*step=*/profile.requires_pairing_mode ? 4 : 3);
    this->host_.publish_status("Reading key - press the button once");
    if (kick)
      this->th_.link().request_connection(this->host_.device());
  });
}

void ProvisioningTask::cancel_read_key_retry() {
  this->read_key_not_before_ms_ = 0;
  this->th_.task_cancel_timeout("prov_read_key_retry");
}

void ProvisioningTask::on_connected(ShellyBluTaskHost &host) {
  const ProvisioningProfile &profile = this->host_.profile();
  ShellyBluLink &link = host.link();
  if (this->phase_ == ProvPhase::BOND) {
    ESP_LOGD(TAG, "prov: bond: success next_phase=write_passkey");
    this->host_.cancel_action_reminder();
    this->phase_ = ProvPhase::WRITE_PASSKEY;
    this->host_.announce_step(profile.requires_pairing_mode ? 3 : 2, "bonded");
    this->host_.publish_status("Bonded");
    link.disconnect();

  } else if (this->phase_ == ProvPhase::WRITE_PASSKEY) {
    this->host_.cancel_action_reminder();  // the press the banner asked for has arrived
    const uint32_t passkey = this->host_.passkey();
    ESP_LOGD(TAG, "prov: write_passkey: start value=%u", (unsigned) passkey);
    uint8_t data[4] = {
        (uint8_t) (passkey & 0xFF),
        (uint8_t) ((passkey >> 8) & 0xFF),
        (uint8_t) ((passkey >> 16) & 0xFF),
        (uint8_t) ((passkey >> 24) & 0xFF),
    };
    // Write via Write-Without-Response: some devices (e.g. SBRC-005B) apply the
    // passkey but never send a Write Response, so a Write Request would time out
    // even though the value took effect. We therefore don't trust the write ACK and
    // always proceed to READ_KEY, which verifies success by reading back the key.
    link.gatt_write_char(
        UUID_PASSKEY_LE, data, 4,
        [this](bool ok) {
          if (ok)
            ESP_LOGD(TAG, "prov: write_passkey: sent next_phase=read_key");
          else
            ESP_LOGW(TAG, "prov: write_passkey: enqueue_failed (verifying via read_key)");
          this->phase_ = ProvPhase::READ_KEY;
          // Activating encryption reboots the device, and the AES key only exists after that
          // reboot — reading it straight away returns all zeros (SPEC section 6 and 8).
          this->read_key_attempts_ = 0;
          this->schedule_read_key(PROV_KEY_SETTLE_MS);
          // Write-Without-Response has no ACK; give the command time to transmit before
          // dropping the link (same 500ms settle pattern as locate).
          this->th_.task_set_timeout("prov_write_passkey_settle", 500, [this]() { this->th_.link().disconnect(); });
        },
        /*prefer_no_rsp=*/profile.passkey_write_without_response);

  } else if (this->phase_ == ProvPhase::READ_KEY) {
    this->host_.cancel_action_reminder();  // connected, the press (or the unprompted connect) did its job
    this->read_key_attempts_++;
    this->read_key_not_before_ms_ = 0;
    ESP_LOGD(TAG, "prov: read_key: start attempt=%u/%u", this->read_key_attempts_, PROV_KEY_MAX_ATTEMPTS);
    link.gatt_read_char(UUID_ENC_KEY_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
      // Three outcomes worth telling apart. An all-zero key is not a read failure: the
      // characteristic reads 00…00 while encryption is not active yet (SPEC section 6),
      // which after a passkey write simply means the device has not finished rebooting.
      if (!ok || data == nullptr) {
        this->abort("the encryption key could not be read from the device",
                    "try again; if it keeps failing, factory reset the device");
        this->th_.link().disconnect();
        return;
      }
      if (len != 16) {
        ESP_LOGW(TAG, "prov: read_key: unexpected length len=%d", len);
        this->abort("the device returned an encryption key of the wrong size",
                    "the firmware may be unsupported — please report this");
        this->th_.link().disconnect();
        return;
      }
      bool all_zero = true;
      for (uint16_t i = 0; i < 16; i++) {
        if (data[i] != 0) {
          all_zero = false;
          break;
        }
      }
      if (all_zero && !this->host_.profile().supports_encrypted_bthome) {
        // Not a failure and nothing to wait for: this model never encrypts its advertisements, not even after the
        // official app has provisioned it (SBRC-005B, proven in a capture). The bond and the passkey are done.
        ESP_LOGI(TAG, "prov: read_key: all zero, this model sends no encrypted advertisements: done without a key");
        this->finish_(false);
        this->th_.link().disconnect();
        return;
      }
      if (all_zero) {
        if (this->read_key_attempts_ < PROV_KEY_MAX_ATTEMPTS) {
          this->schedule_read_key(PROV_KEY_RETRY_MS);
          ESP_LOGI(TAG,
                   "prov: read_key: key_still_zero encryption_not_active_yet "
                   "retry_in_s=%u attempt=%u/%u",
                   (unsigned) (PROV_KEY_RETRY_MS / 1000), this->read_key_attempts_, PROV_KEY_MAX_ATTEMPTS);
        } else {
          ESP_LOGW(TAG,
                   "prov: read_key: still zero after %u attempts passkey=%u "
                   "ble_passkey=%u",
                   this->read_key_attempts_, (unsigned) this->host_.passkey(), (unsigned) this->host_.ble_passkey());
          // The passkey write was acknowledged but the device stayed unencrypted. By far
          // the most common cause is writing back the PIN the device already uses.
          this->abort("the device is still unencrypted — the passkey write changed nothing",
                      "passkey must differ from the PIN the device uses right now (ble_passkey)");
        }
        this->th_.link().disconnect();
        return;
      }
      this->host_.store_key(data);
      this->finish();
      this->th_.link().disconnect();
    });
  }
}

void ProvisioningTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  const ProvisioningProfile &profile = this->host_.profile();
  if (this->phase_ == ProvPhase::BOND && this->gate_active()) {
    // Still waiting for the user to put the device into pairing mode; this disconnect is
    // not ours. Leave the gate and its timeout alone.
    ESP_LOGD(TAG, "state: disconnect ignored, provisioning still waiting for the user");

  } else if (this->phase_ == ProvPhase::BOND) {
    // Three distinguishable causes, and the user can only act on the right one: the
    // device was not in pairing mode, we never heard from it at all, or the bond itself
    // was refused while it was.
    ESP_LOGW(TAG, "prov: bond failed pairing_mode=%s shelly_mfg_data=%s", this->saw_pairing_mode_ ? "yes" : "no",
             this->saw_mfg_data_ ? "seen" : "never_seen");
    // A device that advertised pairing mode a moment ago sometimes refuses the very first attempt and takes the
    // next one (seen on the SBDW-002C: "pairing not supported", then a clean bond 15 s later). One retry.
    const uint32_t seen_ms = this->pairing_mode_seen_ms_;
    const bool flag_fresh = seen_ms != 0 && (millis() - seen_ms) < PAIRING_MODE_FRESH_MS;
    if (!this->bond_retried_ && flag_fresh) {
      this->bond_retried_ = true;
      ESP_LOGI(TAG, "prov: bond refused while the device is in pairing mode, trying once more");
      this->th_.link().delete_bond(this->host_.mac());
      this->th_.link().request_connection(this->host_.device());
      return;
    }
    if (!this->saw_mfg_data_) {
      this->abort("the device refused the connection and never advertised to us",
                  "check the MAC address and move the device closer");
    } else if (!this->saw_pairing_mode_) {
      this->abort("the device refused the connection — it was not in pairing mode",
                  this->host_.pairing_mode_hint());
    } else {
      this->abort("the device refused to bond", "factory reset the device, then try again");
    }

  } else if (this->phase_ == ProvPhase::WRITE_PASSKEY) {
    if (!profile.requires_button_press) {
      // Model provisions in one run — reconnect immediately, as before.
      ESP_LOGD(TAG, "prov: bond: done next_phase=write_passkey reconnect_expected=true");
      // But a device that sends only while its button is pressed cannot be reconnected until then.
      // Nothing aborts here (the run watchdog covers it); the banner and the status say what to do.
      this->host_.announce_action("PRESS THE BUTTON ONCE", "PRESS THE BUTTON", "the device sends only while you press it",
                                  "the bridge then writes the new passkey", this->time_left_ms(),
                                  /*step=*/profile.requires_pairing_mode ? 3 : 2);
      this->host_.publish_status("Bonded - press the button once");
      return;
    }
    // The device only accepts the passkey after a physical press. Stay passive until it
    // arrives: needs_connection() returns false while this flag is set, so the bridge
    // will not reconnect on the next advertisement.
    this->waiting_for_press_ = true;
    this->press_wait_started_ms_ = millis();
    this->host_.announce_action("PRESS THE BUTTON ONCE", "PRESS THE BUTTON",
                                "a short press — the device applies the passkey only then", nullptr,
                                PROV_PRESS_TIMEOUT_MS,
                                /*step=*/profile.requires_pairing_mode ? 3 : 2);
    this->host_.publish_status("Press the button");
    this->th_.task_set_timeout("prov_press_timeout", PROV_PRESS_TIMEOUT_MS, [this]() {
      if (!this->waiting_for_press_)
        return;
      this->abort("no button press arrived within 30s", "press the device button while the bridge asks for it");
    });

  } else if (this->phase_ == ProvPhase::READ_KEY) {
    ESP_LOGD(TAG, "prov: write_passkey: done reconnect_expected=true settle_ms=%u", (unsigned) PROV_KEY_SETTLE_MS);
    this->host_.publish_status("Waiting for reboot");
  }
}

// Cancelling unconditionally used to drop both timers while the gate was still armed, leaving provisioning
// stuck in BOND with nothing left to time it out. The gate is torn down exactly when provisioning has
// actually moved on or ended.
// The connection to the device could not even be established (the controller's connect timeout). Only the bond
// phase is handled here: the later phases wait for the device's next advertisement and try again by themselves.
// Without this a run that never got a connection sat in BOND until the watchdog ended it.
void ProvisioningTask::on_connect_failed() {
  if (this->phase_ != ProvPhase::BOND || this->gate_active())
    return;
  if (!this->bond_retried_) {
    this->bond_retried_ = true;
    ESP_LOGI(TAG, "prov: could not connect, trying once more");
    this->th_.link().request_connection(this->host_.device());
    return;
  }
  this->abort("the device could not be reached",
              "put it into pairing mode again and keep it close to the bridge, then try again");
}

void ProvisioningTask::end_gate_after_disconnect() {
  const ProvisioningGate *gate = this->host_.profile().gate;
  if (gate != nullptr && this->phase_ != ProvPhase::BOND) {
    this->waiting_for_gate_ = false;
    this->th_.task_cancel_timeout(gate->press_timer);
    this->th_.task_cancel_timeout(gate->fallback_timer);
  }
}

bool ProvisioningTask::on_status_19(ShellyBluTaskHost &host) {
  // A model with a gate (RC Button 4, Remote Control ZB) drops the link by itself around the passkey write.
  if (this->host_.profile().gate != nullptr &&
      (this->phase_ == ProvPhase::WRITE_PASSKEY || this->phase_ == ProvPhase::READ_KEY)) {
    ESP_LOGI(TAG, "Status 19 during provisioning (expected)");
    return true;
  }
  // Some devices (the Button Tough 1) drop the link themselves right after the passkey write, to
  // reboot into encrypted mode. The phase has moved on to READ_KEY by then and no read has started.
  if (this->phase_ == ProvPhase::READ_KEY && this->read_key_attempts_ == 0) {
    ESP_LOGD(TAG, "prov: write_passkey: status_19_expected device is rebooting");
    return true;
  }
  return false;
}

void ProvisioningTask::cancel_all_timers() {
  this->host_.cancel_action_reminder();
  this->th_.task_cancel_timeout("prov_pairing_mode_timeout");
  this->th_.task_cancel_timeout("prov_press_timeout");
  this->th_.task_cancel_timeout("prov_read_key_retry");
  this->th_.task_cancel_timeout("prov_write_passkey_settle");
  this->th_.task_cancel_timeout("prov_watchdog");
  this->read_key_not_before_ms_ = 0;
}

void ProvisioningTask::abort(const char *reason, const char *hint) {
  const uint8_t step = this->host_.pending_action_step();
  const char *phase = prov_phase_to_str((uint8_t) this->phase_);

  this->cancel_all_timers();
  this->waiting_for_press_ = false;
  this->waiting_for_gate_ = false;
  this->waiting_for_pairing_mode_ = false;
  this->host_.clear_config_press_wait();
  this->phase_ = ProvPhase::NONE;
  this->read_key_attempts_ = 0;

  // phase and step are captured above because both are already cleared by the time the main loop prints
  // the line.
  this->host_.announce_abort(phase, step, reason, hint);
  this->host_.publish_status("Aborted");
  this->host_.notify_pairing_finished(false);
}

void ProvisioningTask::finish() { this->finish_(true); }

void ProvisioningTask::finish_(bool has_key) {
  // From here on the device expects the passkey we just wrote, not its factory PIN. Keeping
  // it means the next bond works without the user copying it into ble_passkey by hand.
  this->host_.remember_passkey(this->host_.passkey());
  this->cancel_all_timers();
  this->waiting_for_press_ = false;
  this->waiting_for_pairing_mode_ = false;
  this->phase_ = ProvPhase::NONE;
  this->read_key_attempts_ = 0;

  if (has_key)
    this->host_.announce_done();
  else
    this->host_.announce_done_without_key();
  this->host_.publish_status("Done");
  this->host_.notify_pairing_finished(true);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
