#pragma once

// The provisioning run of a Shelly BLU device: bond, write the new BTHome passkey, read the key the
// device generates. It owns the phase and everything that belongs to the run (the gates that wait for the
// user, the pairing-mode wait, the read-key retries, the timers) and talks to the device it belongs to
// only through ProvisioningHost, and to the BLE side through ShellyBluLink.
//
// Transitional: the device still dispatches connect, disconnect and status 19 to it itself (while a
// provisioning run is active), instead of the task runner, because the config requests only check their own
// phase and would otherwise start behind a run. The Button Tough 1 builds its key rotation on top of
// the phases (KEY_ROTATION_1, RECONNECT, KEY_ROTATION_2, READ_KEY_FINAL) through the device.

#include "esphome/core/hal.h"
#include "shelly_blu_device.h"
#include "shelly_blu_task.h"
#include "shelly_blu_uuids.h"

#include <cstdint>

namespace esphome {
namespace shelly_blu_bridge {

// --- Provisioning timing ---
// How long to wait for the physical press between the bond and the passkey write.
inline constexpr uint32_t PROV_PRESS_TIMEOUT_MS = 30000;
// Entering pairing mode means holding the device button for about ten seconds, so this window has to
// cover finding the device and fumbling with it, not just the hold itself.
inline constexpr uint32_t PROV_PAIRING_MODE_TIMEOUT_MS = 120000;
// Activating encryption reboots the device; the key only exists afterwards. The capture in SPEC section
// 8 shows 36 s between the passkey write and a successful key read.
inline constexpr uint32_t PROV_KEY_SETTLE_MS = 15000;
inline constexpr uint32_t PROV_KEY_RETRY_MS = 12000;
inline constexpr uint8_t PROV_KEY_MAX_ATTEMPTS = 5;
// Nothing in provisioning should outlive this. Every phase has its own, shorter timer; the watchdog only
// catches the cases where the bridge never reconnects at all and a phase would otherwise stay set forever.
inline constexpr uint32_t PROV_WATCHDOG_MS = 300000;
// A pairing-mode advertisement younger than this counts as "the device is in pairing mode now".
inline constexpr uint32_t PAIRING_MODE_FRESH_MS = 5000;

// Provisioning phases:
//  BOND:          Connect + bond with MITM (Passkey Entry). The BLE SMP passkey equals the device's current
//                 BTHome passkey: the model's factory PIN, or whatever the last provisioning wrote.
//  WRITE_PASSKEY: Reconnect encrypted, write BTHome passkey to activate AES encryption.
//  READ_KEY:      Reconnect WITHOUT encryption, read the newly generated BTHome AES key.
//  KEY_ROTATION_1/RECONNECT/KEY_ROTATION_2/READ_KEY_FINAL are used by Button Tough variant.
enum class ProvPhase : uint8_t {
  NONE,
  BOND,
  WRITE_PASSKEY,
  READ_KEY,
  KEY_ROTATION_1,
  RECONNECT,
  KEY_ROTATION_2,
  READ_KEY_FINAL
};

// A model that cannot be put into pairing mode by the bridge (RC Button 4, Remote Control ZB): the bridge asks
// the user to do it and connects when the device's advertisements carry the pairing flag. The texts and the timer
// name are the model's.
struct ProvisioningGate {
  const char *headline;
  const char *short_headline;
  const char *line1;
  const char *line2;
  const char *press_timer;  // aborts when the remote never enters pairing mode
};

// How a model's provisioning differs from the default run (bond, write the passkey, read the key). Plain
// data, one constant per model, instead of a virtual per switch.
struct ProvisioningProfile {
  // The model only accepts the BTHome passkey after a physical press (SBDW-002C): stop between the bond
  // and the passkey write and wait for it.
  bool requires_button_press = false;
  // After the passkey write the device reboots, then the key is read. Models that send only while their
  // button is pressed are reached through the advertisement that press causes (the default). One that
  // cannot be relied on to advertise (SBDW-002C sends nothing while idle) gets a timer-driven attempt.
  bool kick_read_key_connect = false;
  // The model refuses connections outside pairing mode (SBDW-002C): wait for the pairing-mode flag first.
  bool requires_pairing_mode = false;
  // The SBRC-005B never advertises encrypted BTHome, even after a full provisioning run with the official
  // app. There a persistently zero key is the expected outcome, not a configuration mistake.
  bool supports_encrypted_bthome = true;
  // Some models apply the passkey but never send a Write Response (a Write Request would time out), so
  // provisioning writes it via Write-Without-Response.
  bool passkey_write_without_response = false;
  // Read the device info only on an encrypted link.
  bool info_requires_encryption = false;
  // Non-null for the models above that wait for button activity before the bond.
  const ProvisioningGate *gate = nullptr;
  // While a config request (buzzer, beacon, multiclick, device info, ...) waits for its press, the bridge
  // does not connect on a plain advertisement: only the press, or a frame it cannot read (the device is
  // awake), releases the gate. A model that is reachable on its own (the H&T beacons every 60 s) sets
  // this to false and connects as soon as it can, as before.
  bool press_gate_blocks_connect = true;
};

// An all-zero key means encryption is not active (yet): never a key to store.
bool is_zero_key(const uint8_t *key16);

// Human-readable phase name, for the narration and the diagnostics.
const char *prov_phase_to_str(uint8_t phase);

// What the task needs from the device it belongs to.
class ProvisioningHost {
 public:
  virtual ~ProvisioningHost() = default;

  virtual const ProvisioningProfile &profile() const = 0;
  virtual ShellyBluDevice *device() = 0;
  virtual const uint8_t *mac() const = 0;
  virtual uint32_t last_adv_seen_ms() const = 0;
  virtual uint8_t addr_type() const = 0;

  // The new passkey written to the device, and the PIN used for bonding (only compared, never logged above VERBOSE).
  virtual uint32_t passkey() const = 0;
  virtual uint32_t ble_passkey() const = 0;
  // The key read from the device: stored in memory and in flash, and used from now on.
  virtual void store_key(const uint8_t *key16) = 0;
  // The key read of step READ_KEY gave a real (non-zero) key. A model whose run goes on from here takes over and
  // returns true (Button Tough 1 with key rotation); otherwise the key is stored and the run is done.
  virtual bool continue_after_key(const uint8_t *key16) { return false; }
  // From now on the device expects `passkey` instead of its factory PIN.
  virtual void remember_passkey(uint32_t passkey) = 0;

  // Narration: everything addressed to the user goes through these, never straight to the log.
  virtual void announce_step(uint8_t step, const char *detail) = 0;
  virtual void announce_action(const char *headline, const char *short_headline, const char *line1,
                               const char *line2, uint32_t timeout_ms, uint8_t step) = 0;
  // The model's wording of the very first step ("hold the button ...").
  virtual void announce_instructions() = 0;
  virtual void action_done(const char *what) = 0;
  virtual void cancel_action_reminder() = 0;
  // The step of the banner that was pending (0 = none): read it before the timers are cancelled.
  virtual uint8_t pending_action_step() const = 0;
  virtual void announce_abort(const char *phase, uint8_t step, const char *reason, const char *hint) = 0;
  virtual void announce_done() = 0;
  // The run ended well on a model that has no key to give (it never encrypts).
  virtual void announce_done_without_key() = 0;
  virtual void publish_status(const char *status) = 0;
  // How the user puts this model into pairing mode, as a short imperative ("hold its button ...", "press it 4 times
  // ..."). Used in the abort hints and the status text; models override it.
  virtual const char *pairing_mode_hint() const = 0;
  // A config request that waited for its press is over with the run.
  virtual void clear_config_press_wait() = 0;
  // The run ended: the device's on_pairing_* triggers and the bridge's report.
  virtual void notify_pairing_finished(bool success) = 0;
};

class ProvisioningTask : public ShellyBluTask {
 public:
  ProvisioningTask(ProvisioningHost &host, ShellyBluTaskHost &task_host) : host_(host), th_(task_host) {}

  // --- State, read by the device ---
  ProvPhase phase() const { return this->phase_; }
  void set_phase(ProvPhase p) { this->phase_ = p; }
  bool active() const { return this->phase_ != ProvPhase::NONE; }
  // Parked before the bond for a press (model with a requires_button_press profile), for the pairing-mode flag,
  // or for the first sign of life (ProvisioningGate).
  bool waiting_for_press() const { return this->waiting_for_press_; }
  bool waiting_for_gate() const { return this->waiting_for_gate_; }
  bool waiting_for_pairing_mode() const { return this->waiting_for_pairing_mode_; }
  // True while provisioning is parked waiting for the user, before any connection of its own has been made.
  // A disconnect arriving in that window belongs to something else and must not be mistaken for a failed
  // bond: doing so used to tear down the gate and leave the flow stuck with no timer.
  bool gate_active() const { return this->waiting_for_pairing_mode_ || this->waiting_for_gate_; }
  // Hold off the key read until the device has had time to reboot and generate it.
  bool key_read_held_back() const {
    return this->read_key_not_before_ms_ != 0 && (int32_t) (millis() - this->read_key_not_before_ms_) < 0;
  }
  uint8_t read_key_attempts() const { return this->read_key_attempts_; }
  uint32_t time_left_ms() const {
    const int32_t left = (int32_t) (this->deadline_ms_ - millis());
    return left > 0 ? (uint32_t) left : 0;
  }
  // For a model that replaces start(): sets the end of the whole-run window the banners count down to.
  void arm_deadline() { this->deadline_ms_ = millis() + PROV_WATCHDOG_MS; }

  // --- The run ---
  void start();
  // Called with an advertisement's Allterco flags (bit 4 = pairing mode); from the NimBLE task.
  void on_shelly_adv_flags(uint16_t flags);
  // A BTHome frame while the run waits for a press or for activity. Returns true when the frame was used up.
  bool on_bthome_data(const BtHomeData &data);
  void abort(const char *reason, const char *hint);
  // Ends the run well. The passkey is the one the device expects from now on: the configured one, or for a model that
  // writes its own (key rotation) the last one written.
  void finish() { this->finish_(true, this->host_.passkey()); }
  void finish(uint32_t passkey) { this->finish_(true, passkey); }

  // --- ShellyBluTask (dispatched by the device while a run is active) ---
  const char *name() const override { return "provisioning"; }
  bool needs_encryption() const override { return this->phase_ == ProvPhase::BOND; }
  void on_connected(ShellyBluTaskHost &host) override;
  void on_disconnected(ShellyBluTaskHost &host, bool expected) override;
  bool on_status_19(ShellyBluTaskHost &host) override;
  // The connection attempt itself failed (no link ever came up).
  void on_connect_failed();
  // After every disconnect: tears the gate of a gated model down once the run has moved on or ended.
  void end_gate_after_disconnect();

  // After the passkey write the key read is scheduled; the retry timer asks the user for a press.
  void schedule_read_key(uint32_t delay_ms);
  void cancel_read_key_retry();
  void cancel_pairing_mode_wait();
  void cancel_all_timers();

 protected:
  void start_gated_();
  void finish_(bool has_key, uint32_t passkey);
  const char *target_text_();
  static bool has_any_button_activity_(const BtHomeData &data);

  ProvisioningHost &host_;
  ShellyBluTaskHost &th_;

  ProvPhase phase_{ProvPhase::NONE};
  // Gate between the bond and the passkey write. Some models (SBDW-002C) only accept the passkey after the
  // user has pressed the device button; others provision without it, so a fallback timer connects anyway
  // when no button activity shows up.
  bool waiting_for_press_{false};
  uint32_t press_wait_started_ms_{0};
  // The gate before the bond of a model with a ProvisioningGate.
  bool waiting_for_gate_{false};
  uint32_t gate_wait_started_ms_{0};
  // Gate before the bond. The device only holds a connection while it advertises pairing mode (Allterco
  // manufacturer data, flags bit 4).
  bool waiting_for_pairing_mode_{false};
  uint32_t pairing_mode_wait_started_ms_{0};
  bool saw_pairing_mode_{false};
  // The bond is tried a second time once when the device refuses it while advertising pairing mode.
  bool bond_retried_{false};
  char target_text_buf_[32]{};
  // millis() of the last advertisement that carried the pairing-mode flag, 0 = never. Written from the BLE
  // callback, read when provisioning starts: a run that starts while the device is already in pairing mode
  // (global pair button, device first) must not tell the user to hold the button.
  volatile uint32_t pairing_mode_seen_ms_{0};
  // Whole-run deadline (start + PROV_WATCHDOG_MS), so a waiting banner can say how long is left.
  uint32_t deadline_ms_{0};
  // Whether the Allterco manufacturer data has ever been parsed for this device. Without it "pairing mode
  // not seen" is ambiguous: flag clear, or flags never received at all.
  bool saw_mfg_data_{false};
  // Reading the key back right after the passkey write returns all zeros: the device reboots to activate
  // encryption and only generates the key afterwards (SPEC section 6 and 8). Counts how often the read has
  // come back zeroed.
  uint8_t read_key_attempts_{0};
  uint32_t read_key_not_before_ms_{0};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
