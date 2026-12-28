#include "shelly_blu_bt_home_device.h"
#include "common_format.h"
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

void ShellyBluBtHomeDevice::start_provisioning() { prov_task_.start(); }

void ShellyBluBtHomeDevice::on_shelly_adv_flags(uint16_t flags) {
  SHELLY_BLU_THREAD_CHECK("ShellyBluBtHomeDevice::on_shelly_adv_flags");
  prov_task_.on_shelly_adv_flags(flags);
}

void ShellyBluBtHomeDevice::announce_provisioning_instructions_() {
  // The button family enters pairing mode on a long hold. Models that differ (the Door/
  // Window holds for less, the RC ZB wants four presses) override this.
  announce_action_("HOLD THE BUTTON ON THE DEVICE NOW", "HOLD THE BUTTON",
                   "hold it ~10s, until the device enters pairing mode",
                   "the bridge notices by itself and carries on", PROV_PAIRING_MODE_TIMEOUT_MS,
                   /*step=*/1);
}

void ShellyBluBtHomeDevice::save_key_to_flash_() {
  // The key read answers in the NimBLE task, and ESPHome's list of pending preference writes has no lock.
  this->defer([this]() {
    pref_.save(&encryption_key_);
    ESP_LOGD(TAG, "state: encryption_key_saved_to_flash=true");
  });
}

// The one place that writes a stored key to the log on request, without a connection to the device.
// The key is printed in full, so it lands in every log sink: the block says so.
void ShellyBluBtHomeDevice::log_encryption_key() {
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
