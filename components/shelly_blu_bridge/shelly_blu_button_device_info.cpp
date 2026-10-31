#include "shelly_blu_button.h"
#include "common_format.h"
#include "esphome/core/log.h"

#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"

#include "mbedtls/base64.h"
#include "cJSON.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

static bool base64url_decode(const std::string &input, std::string &output) {
  std::string base64 = input;
  for (char &c : base64) {
    if (c == '-')
      c = '+';
    else if (c == '_')
      c = '/';
  }

  while (base64.length() % 4 != 0) {
    base64 += '=';
  }

  size_t olen = 0;
  int ret = mbedtls_base64_decode(nullptr, 0, &olen,
                                  (const unsigned char *) base64.c_str(), base64.length());
  if (ret != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL && ret != 0) {
    ESP_LOGE(TAG, "Base64url decode size check failed: %d", ret);
    return false;
  }

  output.resize(olen);
  ret = mbedtls_base64_decode((unsigned char *) &output[0], olen, &olen,
                              (const unsigned char *) base64.c_str(), base64.length());

  if (ret != 0) {
    ESP_LOGE(TAG, "Base64url decode failed: %d", ret);
    return false;
  }

  output.resize(olen);
  return true;
}

void ShellyBluButton::trigger_device_info_read() {
  if (config_phase_ != ButtonConfigPhase::NONE) {
    ESP_LOGW(TAG, "config: already in progress phase=%s", config_phase_to_str((uint8_t) config_phase_));
    return;
  }
  if (waiting_for_button_press_) {
    ESP_LOGW(TAG, "config: already waiting for a button press");
    return;
  }

  if (!firmware_version_sensor_) {
    ESP_LOGI(TAG, "Firmware sensor not configured - values will be logged only");
  }

  ESP_LOGD(TAG, "config: device_info requested");
  config_phase_ = ButtonConfigPhase::READ_DEVICE_INFO;
  request_config_press_("this wakes the device so it can be read");

  device_info_step_ = DeviceInfoReadStep::IDLE;
  jwt_part1_.clear();
  jwt_part2_.clear();
  memset(bthome_key_, 0, sizeof(bthome_key_));
  bootloader_mac_.clear();

  this->set_timeout("read_device_info_button_press_timeout", CONFIG_PRESS_TIMEOUT_MS, [this]() {
    if (!waiting_for_button_press_ || config_phase_ != ButtonConfigPhase::READ_DEVICE_INFO)
      return;
    abort_config_("no button press arrived in time",
                  "press the device button while the bridge asks for it");
  });
}

static int button_firmware_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    uint8_t data[128] = {};
    if (len > sizeof(data))
      len = sizeof(data);

    ble_hs_mbuf_to_flat(attr->om, data, len, nullptr);
    button->on_firmware_version_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "Firmware version read failed: status=%d", error ? error->status : -1);
    button->on_firmware_version_read(false, nullptr, 0);
  }

  return 0;
}

void ShellyBluButton::discover_firmware_version() {
  device_info_step_ = DeviceInfoReadStep::FIRMWARE;

  ESP_LOGV(TAG, "Device info step 1/9: Reading firmware version");

  uint16_t conn_handle = this->bridge_->get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0014,
                          button_firmware_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate firmware version read: rc=%d", rc);
    on_firmware_version_read(false, nullptr, 0);
  }
}

void ShellyBluButton::on_firmware_version_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len > 0) {
    std::string fw_version(reinterpret_cast<const char *>(data), len);

    ESP_LOGD(TAG, "device_info: firmware=%s", fw_version.c_str());

    if (firmware_version_sensor_ != nullptr) {
      firmware_version_sensor_->publish_state(fw_version);
    }

    firmware_version_read_ = true;
  } else {
    ESP_LOGW(TAG, "device_info: firmware_read_failed skipped=true");
  }

  if (config_phase_ == ButtonConfigPhase::READ_DEVICE_INFO) {
    read_jwt_part1();
  } else {
    this->set_timeout("disconnect_after_fw_read", 200, [this]() {
      ESP_LOGD(TAG, "Disconnecting after firmware read...");
      this->bridge_->disconnect();
    });
  }
}

static int button_jwt_part1_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    uint8_t data[256] = {};
    if (len > sizeof(data))
      len = sizeof(data);

    ble_hs_mbuf_to_flat(attr->om, data, len, nullptr);
    button->on_jwt_part1_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "JWT Part 1 read failed: status=%d", error ? error->status : -1);
    button->on_jwt_part1_read(false, nullptr, 0);
  }

  return 0;
}

void ShellyBluButton::read_jwt_part1() {
  device_info_step_ = DeviceInfoReadStep::JWT_PART1;

  ESP_LOGV(TAG, "Device info step 2/9: Reading JWT part 1");

  uint16_t conn_handle = this->bridge_->get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0023,
                          button_jwt_part1_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate JWT Part 1 read: rc=%d", rc);
    on_jwt_part1_read(false, nullptr, 0);
  }
}

void ShellyBluButton::on_jwt_part1_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len > 0) {
    jwt_part1_ = std::string(reinterpret_cast<const char *>(data), len);
    ESP_LOGD(TAG, "JWT part 1: %d bytes", len);
  } else {
    ESP_LOGW(TAG, "Failed to read JWT part 1 (skipping)");
  }

  read_jwt_part2();
}

static int button_jwt_part2_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    uint8_t data[64] = {};
    if (len > sizeof(data))
      len = sizeof(data);

    ble_hs_mbuf_to_flat(attr->om, data, len, nullptr);
    button->on_jwt_part2_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "JWT Part 2 read failed: status=%d", error ? error->status : -1);
    button->on_jwt_part2_read(false, nullptr, 0);
  }

  return 0;
}

void ShellyBluButton::read_jwt_part2() {
  device_info_step_ = DeviceInfoReadStep::JWT_PART2;

  ESP_LOGV(TAG, "Device info step 3/9: Reading JWT part 2");

  uint16_t conn_handle = this->bridge_->get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0025,
                          button_jwt_part2_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate JWT Part 2 read: rc=%d", rc);
    on_jwt_part2_read(false, nullptr, 0);
  }
}

void ShellyBluButton::on_jwt_part2_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len > 0) {
    jwt_part2_ = std::string(reinterpret_cast<const char *>(data), len);
    ESP_LOGD(TAG, "JWT part 2: %d bytes", len);
  } else {
    ESP_LOGW(TAG, "Failed to read JWT part 2 (skipping)");
  }

  if (!jwt_part1_.empty()) {
    parse_jwt();
  }

  read_bthome_key();
}

void ShellyBluButton::parse_jwt() {
  ESP_LOGD(TAG, "device_info: parse_jwt start");

  std::string jwt_full = jwt_part1_ + jwt_part2_;
  ESP_LOGD(TAG, "Full JWT: %s", jwt_full.c_str());

  size_t dot1 = jwt_full.find('.');
  if (dot1 == std::string::npos) {
    ESP_LOGW(TAG, "Invalid JWT format: no first dot");
    return;
  }

  size_t dot2 = jwt_full.find('.', dot1 + 1);
  if (dot2 == std::string::npos) {
    ESP_LOGW(TAG, "Invalid JWT format: no second dot");
    return;
  }

  std::string payload_b64url = jwt_full.substr(dot1 + 1, dot2 - dot1 - 1);
  ESP_LOGD(TAG, "Payload (Base64url): %s", payload_b64url.c_str());

  std::string payload_json;
  if (!base64url_decode(payload_b64url, payload_json)) {
    ESP_LOGW(TAG, "Failed to decode JWT payload");
    return;
  }

  ESP_LOGI(TAG, "JWT Payload (JSON): %s", payload_json.c_str());

  cJSON *root = cJSON_Parse(payload_json.c_str());
  if (root == nullptr) {
    ESP_LOGW(TAG, "Failed to parse JWT JSON");
    return;
  }

  cJSON *model = cJSON_GetObjectItem(root, "m");
  if (model && cJSON_IsString(model)) {
    std::string model_str = model->valuestring;
    ESP_LOGD(TAG, "device_info: model=%s", model_str.c_str());

    if (model_number_sensor_) {
      model_number_sensor_->publish_state(model_str);
    }
  }

  cJSON *mac = cJSON_GetObjectItem(root, "mac");
  if (mac && cJSON_IsString(mac)) {
    ESP_LOGD(TAG, "device_info: mac=%s", mac->valuestring);
  }

  cJSON *bootloader = cJSON_GetObjectItem(root, "b");
  if (bootloader && cJSON_IsString(bootloader)) {
    ESP_LOGD(TAG, "device_info: bootloader=%s", bootloader->valuestring);
  }

  cJSON *fingerprint = cJSON_GetObjectItem(root, "fp");
  if (fingerprint && cJSON_IsString(fingerprint)) {
    ESP_LOGD(TAG, "device_info: fingerprint=%s", fingerprint->valuestring);
  }

  cJSON_Delete(root);
}

static int button_bthome_key_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    uint8_t data[16] = {};
    if (len > sizeof(data))
      len = sizeof(data);

    ble_hs_mbuf_to_flat(attr->om, data, len, nullptr);
    button->on_bthome_key_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "BTHome Key read failed: status=%d", error ? error->status : -1);
    button->on_bthome_key_read(false, nullptr, 0);
  }

  return 0;
}

void ShellyBluButton::read_bthome_key() {
  device_info_step_ = DeviceInfoReadStep::BTHOME_KEY;

  uint16_t conn_handle = this->bridge_->get_conn_handle();
  struct ble_gap_conn_desc desc;
  if (ble_gap_conn_find(conn_handle, &desc) != 0 || !desc.sec_state.encrypted) {
    ESP_LOGI(TAG, "Skipping BTHome key read: connection is not encrypted");
    read_bootloader_mac();
    return;
  }

  ESP_LOGV(TAG, "Device info step 4/9: Reading BTHome encryption key");

  int rc = ble_gattc_read(conn_handle, 0x0027,
                          button_bthome_key_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate BTHome Key read: rc=%d", rc);
    on_bthome_key_read(false, nullptr, 0);
  }
}

void ShellyBluButton::on_bthome_key_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len == 16) {
    memcpy(bthome_key_, data, 16);

    bool all_zero = true;
    for (int i = 0; i < 16; i++) {
      if (bthome_key_[i] != 0) {
        all_zero = false;
        break;
      }
    }

    if (all_zero) {
      ESP_LOGI(TAG, "BTHome key: not configured (all zeros)");
    } else {
      ESP_LOGI(TAG, "BTHome key: %02X%02X%02X%02X...%02X%02X (16 bytes)",
               bthome_key_[0], bthome_key_[1], bthome_key_[2], bthome_key_[3],
               bthome_key_[14], bthome_key_[15]);
      ESP_LOGD(TAG, "Full key: %02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X",
               bthome_key_[0], bthome_key_[1], bthome_key_[2], bthome_key_[3],
               bthome_key_[4], bthome_key_[5], bthome_key_[6], bthome_key_[7],
               bthome_key_[8], bthome_key_[9], bthome_key_[10], bthome_key_[11],
               bthome_key_[12], bthome_key_[13], bthome_key_[14], bthome_key_[15]);
    }
  } else {
    ESP_LOGW(TAG, "device_info: bthome_key_read_failed skipped=true");
  }

  read_bootloader_mac();
}

static int button_bootloader_mac_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    uint8_t data[6] = {};
    if (len > sizeof(data))
      len = sizeof(data);

    ble_hs_mbuf_to_flat(attr->om, data, len, nullptr);
    button->on_bootloader_mac_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "Bootloader MAC read failed: status=%d", error ? error->status : -1);
    button->on_bootloader_mac_read(false, nullptr, 0);
  }

  return 0;
}

void ShellyBluButton::read_bootloader_mac() {
  device_info_step_ = DeviceInfoReadStep::BOOTLOADER_MAC;

  ESP_LOGV(TAG, "Device info step 5/9: Reading bootloader MAC");

  uint16_t conn_handle = this->bridge_->get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0021,
                          button_bootloader_mac_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate Bootloader MAC read: rc=%d", rc);
    on_bootloader_mac_read(false, nullptr, 0);
  }
}

void ShellyBluButton::on_bootloader_mac_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len == 6) {
    bootloader_mac_ = format_mac(data, false);
    ESP_LOGI(TAG, "Bootloader MAC: %s", bootloader_mac_.c_str());

    if (bootloader_mac_sensor_) {
      bootloader_mac_sensor_->publish_state(bootloader_mac_);
    }
  } else {
    ESP_LOGW(TAG, "Failed to read bootloader MAC (skipping)");
  }

  read_multiclick_speed();
}

void ShellyBluButton::read_multiclick_speed() {
  device_info_step_ = DeviceInfoReadStep::MULTICLICK_READ;

  ESP_LOGV(TAG, "Device info step 6/9: Reading multiclick speed (UUID 35c8...)");

  this->bridge_->gatt_read_char(UUID_MULTICLICK_SPEED_LE,
    [this](bool ok, const uint8_t *data, uint16_t len) {
      ESP_LOGD(TAG, "config: multiclick: verify_read_callback ok=%d len=%u", ok ? 1 : 0, len);
      if (ok && data != nullptr && len >= 1) {
        uint8_t speed_idx = data[0];
        if (speed_idx > 5) {
          ESP_LOGW(TAG, "Multiclick spec read idx out of range: %u (len=%u)", speed_idx, len);
          speed_idx = 2;
        }
        ESP_LOGV(TAG, "config: multiclick: verify_payload=%02X idx=%u len=%u", speed_idx, speed_idx, len);
        this->on_multiclick_speed_read(speed_idx);
      } else {
        ESP_LOGW(TAG, "Failed to read multiclick speed via UUID 35c8... (ok=%d len=%u)", ok ? 1 : 0, len);
        if (verify_multiclick_after_write_) {
          this->cancel_timeout("multiclick_verify_start");
          this->cancel_timeout("multiclick_verify_watchdog");
          multiclick_speed_ = desired_multiclick_speed_;
          pending_multiclick_write_ = false;
          verify_multiclick_after_write_ = false;
          multiclick_verify_reads_remaining_ = 0;
          ESP_LOGW(TAG, "Multiclick verify read unavailable after successful write - accepting write result (idx=%u)",
                   multiclick_speed_);
          publish_multiclick_entities_();
          save_state_cache_();
          this->bridge_->disconnect();
          return;
        }
        read_mode_flags();
      }
    });
}

void ShellyBluButton::on_multiclick_speed_read(uint8_t speed_index) {
  if (speed_index > 5)
    speed_index = 2;

  ESP_LOGD(TAG, "config: multiclick: verify_decode idx=%u verify=%s target=%u",
           speed_index,
           verify_multiclick_after_write_ ? "yes" : "no",
           desired_multiclick_speed_);

  if (verify_multiclick_after_write_) {
    if (speed_index == desired_multiclick_speed_) {
      this->cancel_timeout("multiclick_verify_start");
      this->cancel_timeout("multiclick_verify_watchdog");
      multiclick_speed_ = speed_index;
      pending_multiclick_write_ = false;
      verify_multiclick_after_write_ = false;
      multiclick_verify_reads_remaining_ = 0;
      ESP_LOGI(TAG, "announce: multiclick: success applied_idx=%u delay_ms=%u",
               speed_index,
               MULTICLICK_SPEEDS_MS[speed_index]);
      publish_multiclick_entities_();
      save_state_cache_();
    } else {
      if (multiclick_verify_reads_remaining_ > 0)
        multiclick_verify_reads_remaining_--;

      if (multiclick_verify_reads_remaining_ > 0) {
        ESP_LOGW(TAG, "config: multiclick: verify_mismatch target=%u read=%u retry_left=%u",
                 desired_multiclick_speed_, speed_index, multiclick_verify_reads_remaining_);
        this->set_timeout("multiclick_verify_retry", 120, [this]() { read_multiclick_speed(); });
        return;
      }

      this->cancel_timeout("multiclick_verify_start");
      this->cancel_timeout("multiclick_verify_watchdog");
      uint8_t target_speed = desired_multiclick_speed_;
      multiclick_speed_ = previous_multiclick_speed_;
      pending_multiclick_write_ = false;
      verify_multiclick_after_write_ = false;
      multiclick_verify_reads_remaining_ = 0;
      desired_multiclick_speed_ = multiclick_speed_;
      ESP_LOGW(TAG, "announce: multiclick: failed reason=verify_mismatch target=%u last_read=%u restoring_previous=true",
               target_speed, speed_index);
      publish_multiclick_entities_();
    }
  } else {
    multiclick_speed_ = speed_index;
    desired_multiclick_speed_ = speed_index;
    ESP_LOGD(TAG, "device_info: multiclick_speed idx=%u delay_ms=%u",
             speed_index, MULTICLICK_SPEEDS_MS[speed_index]);
    publish_multiclick_entities_();
    save_state_cache_();
  }

  if (verify_multiclick_after_write_)
    return;
  read_mode_flags();
}

static int button_mode_flags_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    if (len >= 1) {
      uint8_t flags = 0;
      ble_hs_mbuf_to_flat(attr->om, &flags, 1, nullptr);
      button->on_mode_flags_read(flags);
    } else {
      ESP_LOGW(TAG, "Invalid mode flags data length: %u", len);
    }
  } else {
    ESP_LOGW(TAG, "Failed to read mode flags: status=%d", error ? error->status : -1);
  }

  return 0;
}

void ShellyBluButton::read_mode_flags() {
  device_info_step_ = DeviceInfoReadStep::MODE_FLAGS_READ;

  ESP_LOGV(TAG, "Device info step 7/9: Reading mode flags (0x002B)");

  uint16_t conn_handle = this->bridge_->get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x002B,
                          button_mode_flags_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate mode flags read: rc=%d", rc);
    read_max_clicks();
  }
}

void ShellyBluButton::on_mode_flags_read(uint8_t flags) {
  buzzer_enabled_ = (flags & 0x01) != 0;

  ESP_LOGD(TAG, "device_info: mode_flags=0x%02X buzzer=%s beacon=%s",
           flags,
           buzzer_enabled_ ? "ON" : "OFF",
           beacon_enabled_ ? "ON" : "OFF");

  desired_buzzer_enabled_ = buzzer_enabled_;
  if (buzzer_switch_entity_ != nullptr)
    buzzer_switch_entity_->publish_state(buzzer_enabled_);
  save_state_cache_();

  read_max_clicks();
}

void ShellyBluButton::read_max_clicks() {
  device_info_step_ = DeviceInfoReadStep::MAX_CLICKS_READ;

  ESP_LOGV(TAG, "Device info step 8/9: Skipping max clicks read (reserved/undocumented on this firmware)");

  read_status();
}

static int button_status_read_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    struct ble_gatt_attr *attr,
    void *arg) {
  auto *button = static_cast<ShellyBluButton *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    if (len >= 1) {
      uint8_t status = 0;
      ble_hs_mbuf_to_flat(attr->om, &status, 1, nullptr);
      button->on_status_read(status);
    } else {
      ESP_LOGW(TAG, "Invalid status data length: %u", len);
    }
  } else {
    ESP_LOGW(TAG, "Failed to read status: status=%d", error ? error->status : -1);
  }

  return 0;
}

void ShellyBluButton::read_status() {
  device_info_step_ = DeviceInfoReadStep::STATUS_READ;

  ESP_LOGV(TAG, "Device info step 9/9: Reading status (0x001F)");

  uint16_t conn_handle = this->bridge_->get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x001F,
                          button_status_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate status read: rc=%d", rc);
    device_info_complete();
  }
}

void ShellyBluButton::on_status_read(uint8_t status) {
  status_byte_ = status;

  bool buzzer_active = (status & 0x01) != 0;
  bool low_battery = (status & 0x02) != 0;
  bool pairing = (status & 0x04) != 0;

  ESP_LOGD(TAG, "device_info: status=0x%02X buzzer_active=%d low_battery=%d pairing=%d",
           status, buzzer_active, low_battery, pairing);

  if (status_sensor_ != nullptr) {
    if (status == 0x00) {
      status_sensor_->publish_state("Idle");
    } else {
      char buf[64];
      snprintf(buf, sizeof(buf), "0x%02X", status);
      status_sensor_->publish_state(buf);
    }
  }

  save_state_cache_();
  device_info_complete();
}

void ShellyBluButton::device_info_complete() {
  device_info_step_ = DeviceInfoReadStep::COMPLETE;

  ESP_LOGI(TAG, "announce: device_info: success multiclick_ms=%u max_clicks=%u status=0x%02X buzzer=%s beacon=%s",
           MULTICLICK_SPEEDS_MS[multiclick_speed_], max_clicks_, status_byte_,
           buzzer_enabled_ ? "ON" : "OFF",
           beacon_enabled_ ? "ON" : "OFF");

  this->set_timeout("disconnect_after_device_info", 200, [this]() {
    ESP_LOGD(TAG, "Disconnecting after device info read...");
    this->bridge_->disconnect();
  });
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
