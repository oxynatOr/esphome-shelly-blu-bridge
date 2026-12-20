// User-facing narration for the provisioning and configuration flows.
//
// Two things make this its own file rather than ESP_LOG calls at the call sites.
//
// 1. The messages are produced inside NimBLE GAP callbacks, i.e. on the nimble_host task.
//    ESPHome's logger appends the task name to every line that does not come from the main
//    loop and prints it in bold red (components/logger/log_buffer.h). That marker sat on
//    every provisioning line and made the colour useless as a signal. Queueing the lines
//    and flushing them from the main loop removes it, and incidentally puts them back in
//    chronological order relative to the sensor publishes.
//
// 2. It keeps one vocabulary in one place. Before this, four files announced the same
//    "press the button" in four slightly different ways, and the terminal paths disagreed
//    on whether stopping was an E, a W, or nothing at all.
//
// Diagnostics (state:, timing:, ble:, prov:) deliberately do NOT come through here — for
// those, knowing which task produced the line is useful.

#include "shelly_blu_bt_home_device.h"
#include "common_format.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

static const char *const FRAME = "==================================================";

const char *config_phase_to_str(uint8_t phase) {
  switch (phase) {
    case 0:  return "idle";
    case 1:  return "multiclick";
    case 2:  return "buzzer";
    case 3:  return "beacon";
    case 4:  return "locate";
    case 5:  return "time_sync";
    case 6:  return "device_info";
    case 7:  return "factory_reset";
    case 8:  return "bthome_sample";
    case 9:  return "device_settings";
    default: return "unknown";
  }
}

uint8_t ShellyBluBtHomeDevice::prov_step_total_() const {
  // bond, write_passkey, read_key — plus the pairing-mode wait where a model needs one.
  return prov_requires_pairing_mode_() ? 4 : 3;
}

// Which device a message is about: with several in one log, "press the button" alone does not say which. The name
// is the one of the sub-device (the packages call the sensor just "Provisioning"), else the one of the
// provisioning status sensor ("Office Window - Provisioning"), plus the address.
std::string ShellyBluBtHomeDevice::log_label_() const {
  const std::string mac = format_mac(peer_addr_);
  if (prov_status_sensor_ == nullptr)
    return mac;
#ifdef USE_DEVICES
  auto *device = prov_status_sensor_->get_device();
  if (device != nullptr)
    return std::string(device->get_name()) + " (" + mac + ")";
#endif
  char buffer[ENTITY_NAME_BUF_SIZE];
  std::string name = prov_status_sensor_->get_name_to(buffer).str();
  const size_t suffix = name.rfind(" - ");
  if (suffix != std::string::npos)
    name.resize(suffix);
  return name + " (" + mac + ")";
}

// ==================== Queue ====================

void ShellyBluBtHomeDevice::queue_announce_(const AnnounceMsg &msg) {
  {
    LockGuard guard(announce_mutex_);
    if (announce_count_ >= ANNOUNCE_QUEUE_LEN) {
      // Dropping is better than blocking a BLE callback. In practice the queue never grows
      // past three: one step line plus a four-line banner counts as two messages.
      ESP_LOGW(TAG, "announce queue full, dropping a message");
      return;
    }
    announce_queue_[(announce_head_ + announce_count_) % ANNOUNCE_QUEUE_LEN] = msg;
    announce_count_++;
  }
  this->defer("announce", [this]() { this->flush_announcements_(); });
}

void ShellyBluBtHomeDevice::flush_announcements_() {
  const std::string who = this->log_label_();
  while (true) {
    AnnounceMsg m;
    {
      LockGuard guard(announce_mutex_);
      if (announce_count_ == 0)
        break;
      m = announce_queue_[announce_head_];
      announce_head_ = (announce_head_ + 1) % ANNOUNCE_QUEUE_LEN;
      announce_count_--;
    }

    switch (m.kind) {
      case AnnounceKind::STEP:
        if (m.b != nullptr) {
          ESP_LOGI(TAG, "prov: step=%u/%u %s — %s", m.step, prov_step_total_(), m.a, m.b);
        } else {
          ESP_LOGI(TAG, "prov: step=%u/%u %s", m.step, prov_step_total_(), m.a);
        }
        break;

      case AnnounceKind::BANNER:
        ESP_LOGW(TAG, "%s", FRAME);
        // ERROR only for the headline: red is the point, but a pending action must not
        // drown every error filter the user has.
        ESP_LOGE(TAG, "   >>>  %s  <<<", m.a);
        ESP_LOGW(TAG, "   device: %s", who.c_str());
        if (m.b != nullptr)
          ESP_LOGW(TAG, "   %s", m.b);
        if (m.c != nullptr)
          ESP_LOGW(TAG, "   %s", m.c);
        if (m.step != 0) {
          ESP_LOGW(TAG, "   step %u/%u · %us left", m.step, prov_step_total_(), m.num);
        } else {
          ESP_LOGW(TAG, "   %us left", m.num);
        }
        ESP_LOGW(TAG, "%s", FRAME);
        break;

      case AnnounceKind::NOTICE:
        ESP_LOGW(TAG, "%s", FRAME);
        ESP_LOGE(TAG, "   >>>  %s  <<<", m.a);
        ESP_LOGW(TAG, "   device: %s", who.c_str());
        if (m.b != nullptr)
          ESP_LOGW(TAG, "   %s", m.b);
        if (m.c != nullptr)
          ESP_LOGW(TAG, "   %s", m.c);
        ESP_LOGW(TAG, "%s", FRAME);
        break;

      case AnnounceKind::REMINDER:
        // Framed like the banner it repeats, so both read as the same request.
        ESP_LOGW(TAG, "%s", FRAME);
        ESP_LOGE(TAG, "   >>>  %s  <<<", m.a);
        ESP_LOGW(TAG, "   device: %s", who.c_str());
        ESP_LOGW(TAG, "   %us left", m.num);
        ESP_LOGW(TAG, "%s", FRAME);
        break;

      // a = the phase it stopped in, b = why, c = what to do about it.
      case AnnounceKind::ABORT:
      case AnnounceKind::CONFIG_ABORT:
        ESP_LOGW(TAG, "%s", FRAME);
        ESP_LOGE(TAG, "   ***  %s  ***", m.kind == AnnounceKind::ABORT ? "PROVISIONING ABORTED"
                                                                       : "NOT APPLIED");
        ESP_LOGW(TAG, "   device: %s", who.c_str());
        if (m.step != 0) {
          ESP_LOGW(TAG, "   stopped at step %u/%u (%s)", m.step, prov_step_total_(), m.a);
        } else {
          ESP_LOGW(TAG, "   stopped at: %s", m.a);
        }
        if (m.b != nullptr)
          ESP_LOGW(TAG, "   %s", m.b);
        if (m.c != nullptr)
          ESP_LOGW(TAG, "   %s", m.c);
        ESP_LOGW(TAG, "%s", FRAME);
        break;

      case AnnounceKind::DONE:
        ESP_LOGI(TAG, "prov: DONE  key=%02X%02X%02X%02X%02X%02X%02X%02X"
                      "%02X%02X%02X%02X%02X%02X%02X%02X",
                 encryption_key_[0], encryption_key_[1], encryption_key_[2], encryption_key_[3],
                 encryption_key_[4], encryption_key_[5], encryption_key_[6], encryption_key_[7],
                 encryption_key_[8], encryption_key_[9], encryption_key_[10], encryption_key_[11],
                 encryption_key_[12], encryption_key_[13], encryption_key_[14], encryption_key_[15]);
        ESP_LOGW(TAG, "%s", FRAME);
        ESP_LOGW(TAG, "   device: %s", who.c_str());
        // The common misunderstanding is that both of these have to be copied back into
        // the YAML. Neither does: the key and the passkey are both in flash now.
        ESP_LOGW(TAG, "   nothing to change in the YAML — the key and the passkey the");
        ESP_LOGW(TAG, "   device now expects are both stored in flash");
        ESP_LOGW(TAG, "   keep a copy anyway, so a re-flash of the ESP does not lose it:");
        ESP_LOGW(TAG, "   encryption_key: \"%02X%02X%02X%02X%02X%02X%02X%02X"
                      "%02X%02X%02X%02X%02X%02X%02X%02X\"",
                 encryption_key_[0], encryption_key_[1], encryption_key_[2], encryption_key_[3],
                 encryption_key_[4], encryption_key_[5], encryption_key_[6], encryption_key_[7],
                 encryption_key_[8], encryption_key_[9], encryption_key_[10], encryption_key_[11],
                 encryption_key_[12], encryption_key_[13], encryption_key_[14], encryption_key_[15]);
        ESP_LOGW(TAG, "%s", FRAME);
        break;

      case AnnounceKind::DONE_NO_KEY:
        ESP_LOGI(TAG, "prov: DONE  (this model has no key)");
        ESP_LOGW(TAG, "%s", FRAME);
        ESP_LOGW(TAG, "   paired and provisioned: this model sends its events unencrypted, even after");
        ESP_LOGW(TAG, "   the official app has provisioned it, so there is no key and none is needed");
        ESP_LOGW(TAG, "   leave encryption_key out of the YAML; the events parse as they are");
        ESP_LOGW(TAG, "%s", FRAME);
        break;

      case AnnounceKind::HINT:
        ESP_LOGI(TAG, "%s: %s", who.c_str(), m.a);
        break;

      case AnnounceKind::CONFIG_DONE:
        ESP_LOGI(TAG, "config: %s %s (%s)", m.a, m.b, who.c_str());
        break;
    }
  }
}

// ==================== Narration ====================

void ShellyBluBtHomeDevice::announce_prov_step_(uint8_t step, const char *detail) {
  AnnounceMsg m;
  m.kind = AnnounceKind::STEP;
  m.a = prov_phase_to_str((uint8_t) prov_task_.phase());
  m.b = detail;
  m.step = step;
  queue_announce_(m);
}

void ShellyBluBtHomeDevice::announce_action_(const char *headline, const char *short_headline,
                                       const char *line1, const char *line2,
                                       uint32_t timeout_ms, uint8_t step) {
  pending_action_short_ = short_headline;
  pending_action_until_ms_ = millis() + timeout_ms;
  pending_action_step_ = step;

  AnnounceMsg m;
  m.kind = AnnounceKind::BANNER;
  m.a = headline;
  m.b = line1;
  m.c = line2;
  m.num = (uint16_t) (timeout_ms / 1000);
  m.step = step;
  queue_announce_(m);

  // Silence is indistinguishable from a hang, so repeat until the action arrives.
  this->arm_action_reminder_();
}

// A chain of timeouts rather than set_interval(): ESPHome starts an interval after a random offset of up to half its
// period, so the first reminder used to follow the banner within a few seconds and looked like a second banner.
void ShellyBluBtHomeDevice::arm_action_reminder_() {
  this->cancel_timeout("action_reminder");
  this->set_timeout("action_reminder", ACTION_REMINDER_MS, [this]() {
    if (pending_action_short_ == nullptr)
      return;
    const int32_t left_ms = (int32_t) (pending_action_until_ms_ - millis());
    if (left_ms <= 0)
      return;  // The owning timeout fires on its own; just stop nagging.
    AnnounceMsg r;
    r.kind = AnnounceKind::REMINDER;
    r.a = pending_action_short_;
    r.num = (uint16_t) (left_ms / 1000);
    queue_announce_(r);
    this->arm_action_reminder_();
  });
}

void ShellyBluBtHomeDevice::announce_notice_(const char *headline, const char *line1, const char *line2) {
  AnnounceMsg m;
  m.kind = AnnounceKind::NOTICE;
  m.a = headline;
  m.b = line1;
  m.c = line2;
  queue_announce_(m);
}

void ShellyBluBtHomeDevice::cancel_action_reminder_() {
  pending_action_short_ = nullptr;
  pending_action_until_ms_ = 0;
  pending_action_step_ = 0;
  this->cancel_timeout("action_reminder");
}

void ShellyBluBtHomeDevice::action_done_(const char *what) {
  cancel_action_reminder_();
  AnnounceMsg m;
  m.kind = AnnounceKind::HINT;
  m.a = what;
  queue_announce_(m);
}

void ShellyBluBtHomeDevice::publish_prov_status_(const char *status) {
  if (prov_status_sensor_ == nullptr)
    return;
  // Called from the BLE callbacks as well as from loop(), and publish_state() is not thread-safe, so the
  // publish always happens in loop(). The callers pass string literals, so the pointer stays valid.
  this->defer([this, status]() { this->prov_status_sensor_->publish_state(status); });
}

// ==================== Terminal paths ====================

// a = the phase it stopped in (captured before the run was cleared), b = why, c = what to do about it.
void ShellyBluBtHomeDevice::announce_abort(const char *phase, uint8_t step, const char *reason, const char *hint) {
  AnnounceMsg m;
  m.kind = AnnounceKind::ABORT;
  m.a = phase;
  m.b = reason;
  m.c = hint;
  m.step = step;
  queue_announce_(m);
}

void ShellyBluBtHomeDevice::announce_done_without_key() {
  AnnounceMsg m;
  m.kind = AnnounceKind::DONE_NO_KEY;
  queue_announce_(m);
}

void ShellyBluBtHomeDevice::announce_done() {
  AnnounceMsg m;
  m.kind = AnnounceKind::DONE;
  queue_announce_(m);
}

void ShellyBluBtHomeDevice::request_config_press_(const char *what_for) {
  waiting_for_button_press_ = true;
  announce_action_("PRESS THE BUTTON ONCE", "PRESS THE BUTTON",
                   "a short press — a long hold does not count", what_for,
                   config_press_timeout_ms_(), /*step=*/0);
  publish_prov_status_("Press the button");
  this->set_timeout("config_button_press_timeout", config_press_timeout_ms_(), [this]() {
    if (!waiting_for_button_press_)
      return;
    abort_config_("no button press arrived in time",
                  "press the device button while the bridge asks for it");
  });
}

void ShellyBluBtHomeDevice::abort_config_(const char *reason, const char *hint) {
  const char *phase = config_phase_to_str((uint8_t) config_phase_);
  if (config_phase_ == ButtonConfigPhase::DEVICE_SETTINGS)
    on_device_settings_ended_(/*connected=*/false);
  waiting_for_button_press_ = false;
  cancel_action_reminder_();
  this->cancel_timeout("config_button_press_timeout");
  this->cancel_timeout("config_connect_watchdog");
  this->cancel_timeout("config_session_watchdog");
  config_phase_ = ButtonConfigPhase::NONE;
  // The task that was waiting for its press (or running) is over as well; without this the runner stayed
  // busy and refused every later request.
  if (runner_.busy())
    runner_.finish(runner_.active());

  AnnounceMsg m;
  m.kind = AnnounceKind::CONFIG_ABORT;
  m.a = phase;
  m.b = reason;
  m.c = hint;
  queue_announce_(m);
  publish_prov_status_("Idle");
}

void ShellyBluBtHomeDevice::finish_config_(const char *result) {
  const char *phase = config_phase_to_str((uint8_t) config_phase_);
  waiting_for_button_press_ = false;
  cancel_action_reminder_();
  this->cancel_timeout("config_button_press_timeout");
  this->cancel_timeout("config_connect_watchdog");
  this->cancel_timeout("config_session_watchdog");
  config_phase_ = ButtonConfigPhase::NONE;
  if (runner_.busy())
    runner_.finish(runner_.active());
  // INFO, not DEBUG: this used to be the one thing the user could not see — whether the
  // thing they asked for had finished.
  AnnounceMsg m;
  m.kind = AnnounceKind::CONFIG_DONE;
  m.a = phase;
  m.b = result;
  queue_announce_(m);
  publish_prov_status_("Idle");
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
