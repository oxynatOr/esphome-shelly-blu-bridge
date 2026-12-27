#pragma once

#include "../shelly_blu_bridge/shelly_blu_button.h"

namespace esphome {
namespace shelly_blu_button_tough {

class ShellyBluButtonTough : public shelly_blu_bridge::ShellyBluButton {
 public:
  bool needs_connection() const override;
  bool needs_encryption() const override;
  uint32_t get_ble_passkey() const override;
  void start_provisioning() override;
  void on_connected() override;
  void on_disconnected() override;
  void on_connect_failed() override;
  bool on_status_19_disconnect() override;

  // trigger_factory_reset() / trigger_bthome_sample_read() / set_bthome_sample_sensor()
  // are inherited from the base ShellyBluButton.
  void cycle_buzzer_level();
  void set_buzzer_level(uint8_t level);
  void set_dynamic_key_rotation(bool enabled) { dynamic_key_rotation_enabled_ = enabled; }

 private:
  enum class PairAttempt : uint8_t { JUST_WORKS, MITM_CONFIGURED, MITM_LEGACY };
  enum class ToughOp : uint8_t { NONE, BUZZER_LEVEL_WRITE };
  enum class ExpectedDisconnectCause : uint8_t { NONE, BOND_ATTEMPT, KEY_ROTATION };

  // A random PIN (1-999999, 0 would read as "none") other than `current`: writing the same one changes nothing.
  static uint32_t random_passkey_(uint32_t current);
  void write_dynamic_passkey_(uint32_t passkey);
  void read_final_key_();
  void schedule_reconnect_(uint32_t delay_ms);
  void schedule_pair_fallback_retry_(const char *label);
  void handle_buzzer_level_write_();
  // Ends a buzzer level write and tells the user how it went (from any thread: the text goes through the main loop).
  void finish_buzzer_level_(bool ok);

  PairAttempt pair_attempt_ = PairAttempt::JUST_WORKS;
  uint32_t mitm_legacy_passkey_ = 526527;
  bool dynamic_key_rotation_enabled_ = false;
  uint32_t key_rotation_passkey_1_ = 0;
  uint32_t key_rotation_passkey_2_ = 0;
  uint8_t dynamic_passkey_retry_count_ = 0;
  uint8_t final_read_attempts_ = 0;

  ToughOp tough_op_ = ToughOp::NONE;
  ExpectedDisconnectCause expected_disconnect_cause_ = ExpectedDisconnectCause::NONE;
  uint8_t buzzer_level_ = 1;

  static const uint8_t UUID_BUZZER_LEVEL_LE_[16];

 protected:
  // With the rotation on, the key of the normal run is only an intermediate one: goes on with KEY_ROTATION_1.
  bool continue_after_key(const uint8_t *key16) override;

  // The base's steps (the wait for pairing mode, bond, passkey, key read), plus the two key-rotation writes and the
  // final read when the rotation is switched on.
  uint8_t prov_step_total_() const override {
    const uint8_t base = shelly_blu_bridge::ShellyBluButton::prov_step_total_();
    return dynamic_key_rotation_enabled_ ? base + 3 : base;
  }

  const shelly_blu_bridge::ProvisioningProfile &profile() const override {
    // The Tough only holds a bond while it advertises pairing mode (flags bit 4, seen as 0x0019): waiting for the
    // flag keeps the three-way pairing cascade from being spent on attempts the device cannot accept yet.
    static const shelly_blu_bridge::ProvisioningProfile p{.requires_pairing_mode = true, .info_requires_encryption = true};
    return p;
  }
};

using ShellyBluButtonToughPressTrigger       = shelly_blu_bridge::ShellyBluButtonPressTrigger;
using ShellyBluButtonToughDoublePressTrigger = shelly_blu_bridge::ShellyBluButtonDoublePressTrigger;
using ShellyBluButtonToughTriplePressTrigger = shelly_blu_bridge::ShellyBluButtonTriplePressTrigger;
using ShellyBluButtonToughLongPressTrigger   = shelly_blu_bridge::ShellyBluButtonLongPressTrigger;
using ShellyBluButtonToughHoldTrigger        = shelly_blu_bridge::ShellyBluButtonHoldTrigger;

// Tough-specific wrapper buttons — thin alias over the generic
// SHELLY_BLU_DEVICE_ACTION_BUTTON (defined in shelly_blu_bridge.h).
#define SHELLY_BLU_TOUGH_ACTION_BUTTON(NAME, METHOD) \
  SHELLY_BLU_DEVICE_ACTION_BUTTON(NAME, ShellyBluButtonTough, METHOD)

SHELLY_BLU_TOUGH_ACTION_BUTTON(ShellyBluButtonToughProvisioningButton, start_provisioning)
SHELLY_BLU_TOUGH_ACTION_BUTTON(ShellyBluButtonToughBuzzerLevelButton,  cycle_buzzer_level)
SHELLY_BLU_TOUGH_ACTION_BUTTON(ShellyBluButtonToughReadButton,         trigger_device_info_read)

// Factory reset + BTHome sample are now base features; reuse the base wrapper classes.
using ShellyBluButtonToughFactoryResetButton = shelly_blu_bridge::ShellyBluButtonFactoryResetButton;
using ShellyBluButtonToughBTHomeSampleButton = shelly_blu_bridge::ShellyBluButtonBTHomeSampleButton;

}  // namespace shelly_blu_button_tough
}  // namespace esphome
