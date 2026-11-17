#include "shelly_blu_rc_button_4.h"

#include "esphome/core/log.h"
#include "../shelly_blu_bridge/shelly_blu_button_events.h"
#include "../shelly_blu_bridge/common_format.h"

namespace esphome {
namespace shelly_blu_rc_button_4 {

using namespace esphome::shelly_blu_bridge;

static const char *const TAG = "shelly_blu_btn_rc4";

bool ShellyBluRcButton4::prov_gate_active_() const {
  return waiting_for_provisioning_press_ || ShellyBluButton::prov_gate_active_();
}

bool ShellyBluRcButton4::needs_connection() const {
  if (waiting_for_provisioning_press_)
    return false;
  return ShellyBluButton::needs_connection();
}

void ShellyBluRcButton4::start_provisioning() {
  if (this->get_prov_phase_() != ProvPhase::NONE) {
    const uint32_t waited_ms = millis() - provisioning_wait_started_ms_;
    ESP_LOGW(TAG, "prov: already in progress phase=%s waiting_for_press=%s elapsed_ms=%u",
             shelly_blu_bridge::prov_phase_to_str((uint8_t) this->get_prov_phase_()),
             waiting_for_provisioning_press_ ? "yes" : "no", (unsigned) waited_ms);
    return;
  }

  ESP_LOGD(TAG, "prov: requested passkey=%u", (unsigned) this->get_passkey_());

  this->get_bridge()->report_pairing_started();
  this->get_bridge()->delete_bond(this->get_mac());
  this->set_prov_phase_(ProvPhase::BOND);
  waiting_for_provisioning_press_ = true;
  provisioning_wait_started_ms_ = millis();
  this->arm_prov_deadline_();
  this->announce_prov_step_(1, nullptr);
  this->announce_action_("HOLD A BUTTON ON THE REMOTE NOW", "HOLD A BUTTON",
                         "hold it ~10s, until the remote enters pairing mode",
                         "then press any button once when the bridge asks",
                         shelly_blu_bridge::PROV_PRESS_TIMEOUT_MS, /*step=*/1);
  this->publish_prov_status_("Waiting for button");
  // Nothing else covers the whole run on this model either.
  this->set_timeout("prov_watchdog", shelly_blu_bridge::PROV_WATCHDOG_MS, [this]() {
    if (this->get_prov_phase_() == ProvPhase::NONE)
      return;
    waiting_for_provisioning_press_ = false;
    this->abort_provisioning_("the device stopped responding part-way through",
                              "try again, closer to the bridge");
  });

  this->set_timeout("rc4_provisioning_press_timeout", shelly_blu_bridge::PROV_PRESS_TIMEOUT_MS,
                    [this]() {
    if (!waiting_for_provisioning_press_ || this->get_prov_phase_() != ProvPhase::BOND)
      return;
    waiting_for_provisioning_press_ = false;
    this->abort_provisioning_("no button activity arrived in time",
                              "if the remote advertises encrypted-only, factory reset it first");
  });

  this->set_timeout("rc4_provisioning_connect_fallback", 6000, [this]() {
    if (!waiting_for_provisioning_press_ || this->get_prov_phase_() != ProvPhase::BOND)
      return;

    // No readable button event showed up — on an already-encrypted remote the
    // advertisements are undecodable without the key, so connect anyway and let the bond
    // decide. This is why this model has no pairing-mode gate.
    ESP_LOGD(TAG, "prov: no parsable button activity, connecting anyway");
    this->action_done_("no readable button event — connecting anyway");

    // Diagnostic: did the scanner see the target MAC at all during the wait?
    // last_adv_seen_ms == 0    → never seen since boot (button not advertising / out of range)
    // delta > 6000              → seen earlier, but quiet during the last 6s wait
    // delta < 1000              → actively advertising, connect failure is elsewhere
    const uint32_t last_seen = this->get_last_adv_seen_ms();
    const uint32_t since_adv = (last_seen == 0) ? 0xFFFFFFFFu : (millis() - last_seen);
    ESP_LOGD(TAG, "diag: last_adv_seen_ms_ago=%u addr_type=%u", (unsigned) since_adv, this->get_addr_type());

    waiting_for_provisioning_press_ = false;
    this->cancel_timeout("rc4_provisioning_press_timeout");
    this->get_bridge()->request_connection(this);
  });
}

// Slot order is the order of the callback table. 
// On this model 0xFE is a release event and has its own YAML key (on_button_N_release). On the
// other models 0xFE is the hold of firmware older than 1.0.20 (ShellyBluButton::ButtonEvent::HOLD_LEGACY).
// Unverified against an RC Button 4 capture; do not unify the two meanings without one.
// Slot order is the order of the callback table. 0xFE is a release event on this model and has its own
// YAML key (on_button_N_release); on the other models 0xFE is the hold of firmware older than 1.0.20
// (ShellyBluButton::ButtonEvent::HOLD_LEGACY). Unverified against an RC Button 4 capture; do not unify
// the two meanings without one.
static const shelly_blu_bridge::ButtonEventSlot EVENT_SLOTS[] = {
  {0x01, "press"},
  {0x02, "double_press"},
  {0x03, "triple_press"},
  {0x04, "long_press"},
  {0x80, "hold"},
  {0xFE, "release"},
  {0x05, "long_double_press"},
  {0x06, "long_triple_press"},
};

int ShellyBluRcButton4::event_index_(uint8_t event_code) {
  return shelly_blu_bridge::button_event_slot(EVENT_SLOTS, event_code);
}

const char *ShellyBluRcButton4::event_to_str_(uint8_t event_code) {
  return shelly_blu_bridge::button_event_name(EVENT_SLOTS, event_code);
}

void ShellyBluRcButton4::add_on_button_event_callback(uint8_t button_index, uint8_t event_code,
                                                       std::function<void()> &&cb) {
  if (button_index >= BUTTON_COUNT)
    return;
  int idx = event_index_(event_code);
  if (idx < 0)
    return;
  event_cbs_[button_index][idx].add(std::move(cb));
}

void ShellyBluRcButton4::on_bthome_data(const BtHomeData &data) {
  if (data.mic_failed) {
    ShellyBluButton::on_bthome_data(data);  // reports the wrong key once
    return;
  }
  if (!data.valid)
    return;

  const bool read_wait_before = this->is_waiting_for_button_press_();
  const bool prov_wait_before = waiting_for_provisioning_press_;

  if (waiting_for_provisioning_press_ && has_any_button_activity_(data)) {
    const uint32_t waited_ms = millis() - provisioning_wait_started_ms_;
    waiting_for_provisioning_press_ = false;
    this->cancel_timeout("rc4_provisioning_press_timeout");
    this->cancel_timeout("rc4_provisioning_connect_fallback");
    ESP_LOGI(TAG, "announce: pairing: button_activity_detected wait_ms=%u", (unsigned) waited_ms);
    this->get_bridge()->request_connection(this);
    return;
  }

  ShellyBluButton::on_bthome_data(data);

  const bool press_consumed_by_gate =
      (read_wait_before && !this->is_waiting_for_button_press_()) ||
      (prov_wait_before && !waiting_for_provisioning_press_);

  if (!bthome_is_new_packet_id(has_last_packet_id_rc_, last_packet_id_rc_, data.packet_id))
    return;
  last_packet_id_rc_ = data.packet_id;
  has_last_packet_id_rc_ = true;

  const uint8_t event_count = data.button_event_count > BtHomeData::MAX_BUTTON_EVENTS
                                  ? BtHomeData::MAX_BUTTON_EVENTS
                                  : data.button_event_count;

  for (uint8_t i = 0; i < event_count; i++) {
    const uint8_t ev = data.button_events[i];
    if (ev == 0x00)
      continue;

    if (press_consumed_by_gate && ev == static_cast<uint8_t>(ButtonEvent::PRESS))
      continue;

    if (i == 0 && ev == static_cast<uint8_t>(ButtonEvent::PRESS)) {
      if (this->get_config_phase_() == ButtonConfigPhase::READ_DEVICE_INFO ||
          this->get_prov_phase_() != ProvPhase::NONE) {
        ESP_LOGD(TAG, "button_1 press consumed by press-gated flow");
        continue;
      }
    }

    int idx = event_index_(ev);
    if (idx < 0) {
      ESP_LOGW(TAG, "Unknown event for button_%u: 0x%02X", i + 1, ev);
      continue;
    }

    const uint8_t *m = this->get_mac();
    ESP_LOGD(TAG, "Button [%s] button_%u event: %s (0x%02X)",
             format_mac(m).c_str(), i + 1, event_to_str_(ev), ev);

    event_cbs_[i][idx].call();
  }
}

bool ShellyBluRcButton4::has_any_button_activity_(const BtHomeData &data) const {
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

bool ShellyBluRcButton4::needs_encryption() const {
  if (waiting_for_provisioning_press_)
    return false;
  return ShellyBluButton::needs_encryption();
}

bool ShellyBluRcButton4::on_status_19_disconnect() {
  if (this->get_prov_phase_() == ProvPhase::WRITE_PASSKEY || this->get_prov_phase_() == ProvPhase::READ_KEY) {
    ESP_LOGI(TAG, "Status 19 during provisioning (expected)");
    return true;
  }
  return ShellyBluButton::on_status_19_disconnect();
}

void ShellyBluRcButton4::on_disconnected() {
  ShellyBluButton::on_disconnected();
  // Cancelling unconditionally used to drop both timers while the gate was still armed,
  // leaving provisioning stuck in BOND with nothing left to time it out. The base now
  // ignores disconnects that arrive during the gate, so the gate is torn down exactly
  // when provisioning has actually moved on or ended.
  if (this->get_prov_phase_() != ProvPhase::BOND) {
    waiting_for_provisioning_press_ = false;
    this->cancel_timeout("rc4_provisioning_press_timeout");
    this->cancel_timeout("rc4_provisioning_connect_fallback");
  }
}

}  // namespace shelly_blu_rc_button_4
}  // namespace esphome
