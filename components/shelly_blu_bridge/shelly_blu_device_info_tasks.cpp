#include "shelly_blu_device_info_tasks.h"

#include "common_format.h"
#include "esphome/components/select/select.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/log.h"

#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"

#include "mbedtls/base64.h"
#include "cJSON.h"

namespace esphome {
namespace shelly_blu_bridge {

// Same tag as the button family: these lines used to be logged by it.
static const char *const TAG = "shelly_blu_btn";

const char *const MULTICLICK_OPTIONS[6] = {
  "800 ms",
  "550 ms",
  "300 ms",
  "150 ms",
  "90 ms",
  "55 ms",
};

// 35c8a5e2-1cac-4b03-8386-eb6846a1776e (little-endian)
static const uint8_t UUID_MULTICLICK_SPEED_LE[16] = {
  0x6E, 0x77, 0xA1, 0x46,
  0x68, 0xEB,
  0x86, 0x83,
  0x03, 0x4B,
  0xAC, 0x1C, 0xE2, 0xA5, 0xC8, 0x35
};

static std::string format_multiclick_speed(uint8_t speed_index) {
  if (speed_index >= 6)
    speed_index = 2;
  char buf[16];
  snprintf(buf, sizeof(buf), "%ums", MULTICLICK_SPEEDS_MS[speed_index]);
  return std::string(buf);
}

// ==================== Multiclick ====================

void MulticlickTask::publish_entities() const {
  if (this->speed_sensor_ != nullptr)
    this->speed_sensor_->publish_state(format_multiclick_speed(this->speed_));
  if (this->select_ != nullptr && this->speed_ < 6) {
    this->select_->publish_state(MULTICLICK_OPTIONS[this->speed_]);
  }
}

void MulticlickTask::on_connected(ShellyBluTaskHost &host) {
  ESP_LOGD(TAG, "config: multiclick: connected write_start=true");
  this->write_(host);
}

void MulticlickTask::write_(ShellyBluTaskHost &host) {
  uint16_t display_ms = MULTICLICK_SPEEDS_MS[this->desired_];
  uint8_t payload = this->desired_;

  ESP_LOGD(TAG, "config: multiclick: write_start idx=%u delay_ms=%u uuid=35c8 payload_len=1", this->desired_,
           display_ms);
  ESP_LOGV(TAG, "config: multiclick: write_payload=%02X idx=%u", payload, payload);
  ShellyBluTaskHost *h = &host;
  host.link().gatt_write_char(UUID_MULTICLICK_SPEED_LE, &payload, sizeof(payload), [this, h](bool ok) {
    if (!ok) {
      ESP_LOGE(TAG, "config: multiclick: write_failed reason=uuid_not_found_or_rejected");
    }
    this->on_write_complete_(*h, ok);
    if (!ok) {
      h->link().disconnect();
    }
  });
}

void MulticlickTask::on_write_complete_(ShellyBluTaskHost &host, bool success) {
  ShellyBluTaskHost *h = &host;
  if (success) {
    this->verifying_ = true;
    this->verify_reads_left_ = 3;
    ESP_LOGD(TAG, "config: multiclick: write_ok verify_scheduled=true");
    host.task_set_timeout("multiclick_verify_watchdog", 5000, [this, h]() {
      if (!h->task_active(this) || !this->verifying_)
        return;
      ESP_LOGW(TAG, "config: multiclick: verify_watchdog accepting_write idx=%u", this->desired_);
      this->speed_ = this->desired_;
      this->pending_ = false;
      this->verifying_ = false;
      this->verify_reads_left_ = 0;
      this->publish_entities();
      h->task_settings_changed();
      h->link().disconnect();
    });
    host.task_set_timeout("multiclick_verify_start", 60, [this, h]() {
      if (!h->task_active(this) || !this->verifying_)
        return;
      ESP_LOGD(TAG, "config: multiclick: verify_read_start");
      this->info_->set_host(*h);
      this->info_->read_multiclick_speed();
    });
    return;
  } else {
    host.task_cancel_timeout("multiclick_verify_start");
    host.task_cancel_timeout("multiclick_verify_watchdog");
    this->pending_ = false;
    this->verifying_ = false;
    this->verify_reads_left_ = 0;
    this->desired_ = this->speed_;
    this->publish_entities();
    ESP_LOGE(TAG, "announce: multiclick: failed reason=write_rejected");
  }

  host.task_set_timeout("disconnect_after_write", 200, [h]() {
    ESP_LOGD(TAG, "Disconnecting after config write");
    h->link().disconnect();
  });
}

bool MulticlickTask::handle_read(uint8_t speed_index, ShellyBluTaskHost &host) {
  if (speed_index > 5)
    speed_index = 2;

  ESP_LOGD(TAG, "config: multiclick: verify_decode idx=%u verify=%s target=%u", speed_index,
           this->verifying_ ? "yes" : "no", this->desired_);

  if (this->verifying_) {
    if (speed_index == this->desired_) {
      host.task_cancel_timeout("multiclick_verify_start");
      host.task_cancel_timeout("multiclick_verify_watchdog");
      this->speed_ = speed_index;
      this->pending_ = false;
      this->verifying_ = false;
      this->verify_reads_left_ = 0;
      ESP_LOGI(TAG, "announce: multiclick: success applied_idx=%u delay_ms=%u", speed_index,
               MULTICLICK_SPEEDS_MS[speed_index]);
      this->publish_entities();
      host.task_settings_changed();
    } else {
      if (this->verify_reads_left_ > 0)
        this->verify_reads_left_--;

      if (this->verify_reads_left_ > 0) {
        ESP_LOGW(TAG, "config: multiclick: verify_mismatch target=%u read=%u retry_left=%u", this->desired_,
                 speed_index, this->verify_reads_left_);
        ShellyBluTaskHost *h = &host;
        host.task_set_timeout("multiclick_verify_retry", 120, [this, h]() {
          this->info_->set_host(*h);
          this->info_->read_multiclick_speed();
        });
        return false;
      }

      host.task_cancel_timeout("multiclick_verify_start");
      host.task_cancel_timeout("multiclick_verify_watchdog");
      uint8_t target_speed = this->desired_;
      this->speed_ = this->previous_;
      this->pending_ = false;
      this->verifying_ = false;
      this->verify_reads_left_ = 0;
      this->desired_ = this->speed_;
      ESP_LOGW(TAG,
               "announce: multiclick: failed reason=verify_mismatch target=%u last_read=%u restoring_previous=true",
               target_speed, speed_index);
      this->publish_entities();
    }
  } else {
    this->speed_ = speed_index;
    this->desired_ = speed_index;
    ESP_LOGD(TAG, "device_info: multiclick_speed idx=%u delay_ms=%u", speed_index, MULTICLICK_SPEEDS_MS[speed_index]);
    this->publish_entities();
    host.task_settings_changed();
  }

  return !this->verifying_;
}

bool MulticlickTask::handle_read_failed(ShellyBluTaskHost &host) {
  if (!this->verifying_)
    return false;
  host.task_cancel_timeout("multiclick_verify_start");
  host.task_cancel_timeout("multiclick_verify_watchdog");
  this->speed_ = this->desired_;
  this->pending_ = false;
  this->verifying_ = false;
  this->verify_reads_left_ = 0;
  ESP_LOGW(TAG, "Multiclick verify read unavailable after successful write - accepting write result (idx=%u)",
           this->speed_);
  this->publish_entities();
  host.task_settings_changed();
  host.link().disconnect();
  return true;
}

void MulticlickTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  if (this->pending_) {
    this->pending_ = false;
    this->verifying_ = false;
    this->verify_reads_left_ = 0;
    this->desired_ = this->speed_;
    this->publish_entities();
  }
  host.task_finish(this, "done");
}

// ==================== Device info ====================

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

void DeviceInfoTask::publish_max_clicks() const {
  if (this->max_clicks_sensor_ != nullptr) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%u", this->max_clicks_);
    this->max_clicks_sensor_->publish_state(buf);
  }
}

void DeviceInfoTask::begin_session() {
  this->step_ = DeviceInfoReadStep::IDLE;
  this->jwt_part1_.clear();
  this->jwt_part2_.clear();
  memset(this->bthome_key_, 0, sizeof(this->bthome_key_));
  this->bootloader_mac_.clear();
}

void DeviceInfoTask::auto_read_firmware(ShellyBluTaskHost &host) {
  this->host_ = &host;
  this->full_session_ = false;
  this->discover_firmware_version_();
}

void DeviceInfoTask::on_connected(ShellyBluTaskHost &host) {
  this->host_ = &host;
  this->connected_ = true;
  if (this->discovery_started_) {
    bool require_encryption = host.task_requires_encryption();
    ESP_LOGD(TAG, "device_info: connected waiting_encryption=%s", require_encryption ? "required" : "best_effort");
    this->discovery_started_ = false;
    this->full_session_ = true;
    ShellyBluTaskHost *h = &host;
    host.task_set_timeout("device_info_wait", 2000, [this, h]() {
      uint16_t conn_handle = h->link().get_conn_handle();
      struct ble_gap_conn_desc desc;
      bool encrypted = (ble_gap_conn_find(conn_handle, &desc) == 0 && desc.sec_state.encrypted);
      bool require_encryption = h->task_requires_encryption();

      if (encrypted) {
        ESP_LOGD(TAG, "device_info: encryption_confirmed=true");
      } else {
        if (require_encryption) {
          ESP_LOGE(TAG, "announce: device_info: failed reason=encryption_not_established");
          this->full_session_ = false;  // the task ends here, so on_disconnected() will not reset it
          h->task_done(this, false);
          h->link().disconnect();
          return;
        }
        ESP_LOGW(TAG, "device_info: encryption_confirmed=false continuing_with_fallback=true");
      }
      this->discover_firmware_version_();
    });
  } else {
    ESP_LOGD(TAG, "config: device_info: connected discovery_start=true");
    this->discovery_started_ = true;
    host.link().exchange_mtu();
  }
}

void DeviceInfoTask::on_disconnected(ShellyBluTaskHost &host, bool expected) {
  const bool had_link = this->connected_;
  this->connected_ = false;
  this->discovery_started_ = false;
  this->step_ = DeviceInfoReadStep::IDLE;
  this->full_session_ = false;
  if (!had_link) {
    // The link never came up: the device dropped us (a reset device is not bonded any more and refuses).
    host.task_fail(this, "the device refused the connection",
                   "if it was factory reset it has to be paired again first");
    return;
  }
  host.task_finish(this, "done");
}

// --- step 1: firmware

template<size_t N> static uint16_t read_flat(struct ble_gatt_attr *attr, uint8_t (&buf)[N]) {
  uint16_t len = OS_MBUF_PKTLEN(attr->om);
  if (len > N)
    len = N;
  ble_hs_mbuf_to_flat(attr->om, buf, len, nullptr);
  return len;
}

static int button_firmware_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                   struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint8_t data[128] = {};
    uint16_t len = read_flat(attr, data);
    task->on_firmware_version_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "Firmware version read failed: status=%d", error ? error->status : -1);
    task->on_firmware_version_read(false, nullptr, 0);
  }

  return 0;
}

void DeviceInfoTask::discover_firmware_version_() {
  this->step_ = DeviceInfoReadStep::FIRMWARE;

  ESP_LOGV(TAG, "Device info step 1/9: Reading firmware version");

  uint16_t conn_handle = this->host_->link().get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0014, button_firmware_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate firmware version read: rc=%d", rc);
    this->on_firmware_version_read(false, nullptr, 0);
  }
}

void DeviceInfoTask::on_firmware_version_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len > 0) {
    std::string fw_version(reinterpret_cast<const char *>(data), len);

    ESP_LOGD(TAG, "device_info: firmware=%s", fw_version.c_str());

    if (this->firmware_sensor_ != nullptr) {
      this->firmware_sensor_->publish_state(fw_version);
    }

    this->firmware_read_ = true;
  } else {
    ESP_LOGW(TAG, "device_info: firmware_read_failed skipped=true");
  }

  if (this->full_session_) {
    this->read_jwt_part1_();
  } else {
    ShellyBluTaskHost *h = this->host_;
    h->task_set_timeout("disconnect_after_fw_read", 200, [h]() {
      ESP_LOGD(TAG, "Disconnecting after firmware read...");
      h->link().disconnect();
    });
  }
}

// --- step 2: JWT part 1

static int button_jwt_part1_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                    struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint8_t data[256] = {};
    uint16_t len = read_flat(attr, data);
    task->on_jwt_part1_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "JWT Part 1 read failed: status=%d", error ? error->status : -1);
    task->on_jwt_part1_read(false, nullptr, 0);
  }

  return 0;
}

void DeviceInfoTask::read_jwt_part1_() {
  this->step_ = DeviceInfoReadStep::JWT_PART1;

  ESP_LOGV(TAG, "Device info step 2/9: Reading JWT part 1");

  uint16_t conn_handle = this->host_->link().get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0023, button_jwt_part1_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate JWT Part 1 read: rc=%d", rc);
    this->on_jwt_part1_read(false, nullptr, 0);
  }
}

void DeviceInfoTask::on_jwt_part1_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len > 0) {
    this->jwt_part1_ = std::string(reinterpret_cast<const char *>(data), len);
    ESP_LOGD(TAG, "JWT part 1: %d bytes", len);
  } else {
    ESP_LOGW(TAG, "Failed to read JWT part 1 (skipping)");
  }

  this->read_jwt_part2_();
}

// --- step 3: JWT part 2

static int button_jwt_part2_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                    struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint8_t data[64] = {};
    uint16_t len = read_flat(attr, data);
    task->on_jwt_part2_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "JWT Part 2 read failed: status=%d", error ? error->status : -1);
    task->on_jwt_part2_read(false, nullptr, 0);
  }

  return 0;
}

void DeviceInfoTask::read_jwt_part2_() {
  this->step_ = DeviceInfoReadStep::JWT_PART2;

  ESP_LOGV(TAG, "Device info step 3/9: Reading JWT part 2");

  uint16_t conn_handle = this->host_->link().get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0025, button_jwt_part2_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate JWT Part 2 read: rc=%d", rc);
    this->on_jwt_part2_read(false, nullptr, 0);
  }
}

void DeviceInfoTask::on_jwt_part2_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len > 0) {
    this->jwt_part2_ = std::string(reinterpret_cast<const char *>(data), len);
    ESP_LOGD(TAG, "JWT part 2: %d bytes", len);
  } else {
    ESP_LOGW(TAG, "Failed to read JWT part 2 (skipping)");
  }

  if (!this->jwt_part1_.empty()) {
    this->parse_jwt_();
  }

  this->read_bthome_key_();
}

void DeviceInfoTask::parse_jwt_() {
  ESP_LOGD(TAG, "device_info: parse_jwt start");

  std::string jwt_full = this->jwt_part1_ + this->jwt_part2_;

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

    if (this->model_sensor_) {
      this->model_sensor_->publish_state(model_str);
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

// --- step 4: BTHome key

static int button_bthome_key_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                     struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint8_t data[16] = {};
    uint16_t len = read_flat(attr, data);
    task->on_bthome_key_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "BTHome Key read failed: status=%d", error ? error->status : -1);
    task->on_bthome_key_read(false, nullptr, 0);
  }

  return 0;
}

void DeviceInfoTask::read_bthome_key_() {
  this->step_ = DeviceInfoReadStep::BTHOME_KEY;

  uint16_t conn_handle = this->host_->link().get_conn_handle();
  struct ble_gap_conn_desc desc;
  if (ble_gap_conn_find(conn_handle, &desc) != 0 || !desc.sec_state.encrypted) {
    ESP_LOGI(TAG, "Skipping BTHome key read: connection is not encrypted");
    this->read_bootloader_mac_();
    return;
  }

  ESP_LOGV(TAG, "Device info step 4/9: Reading BTHome encryption key");

  int rc = ble_gattc_read(conn_handle, 0x0027, button_bthome_key_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate BTHome Key read: rc=%d", rc);
    this->on_bthome_key_read(false, nullptr, 0);
  }
}

void DeviceInfoTask::on_bthome_key_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len == 16) {
    memcpy(this->bthome_key_, data, 16);

    bool all_zero = true;
    for (int i = 0; i < 16; i++) {
      if (this->bthome_key_[i] != 0) {
        all_zero = false;
        break;
      }
    }

    if (all_zero) {
      ESP_LOGI(TAG, "BTHome key: not configured (all zeros)");
    } else {
      ESP_LOGI(TAG, "BTHome key: %02X%02X%02X%02X...%02X%02X (16 bytes)",
               this->bthome_key_[0], this->bthome_key_[1], this->bthome_key_[2], this->bthome_key_[3],
               this->bthome_key_[14], this->bthome_key_[15]);
    }
  } else {
    ESP_LOGW(TAG, "device_info: bthome_key_read_failed skipped=true");
  }

  this->read_bootloader_mac_();
}

// --- step 5: bootloader MAC

static int button_bootloader_mac_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                         struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint8_t data[6] = {};
    uint16_t len = read_flat(attr, data);
    task->on_bootloader_mac_read(true, data, len);
  } else {
    ESP_LOGW(TAG, "Bootloader MAC read failed: status=%d", error ? error->status : -1);
    task->on_bootloader_mac_read(false, nullptr, 0);
  }

  return 0;
}

void DeviceInfoTask::read_bootloader_mac_() {
  this->step_ = DeviceInfoReadStep::BOOTLOADER_MAC;

  ESP_LOGV(TAG, "Device info step 5/9: Reading bootloader MAC");

  uint16_t conn_handle = this->host_->link().get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x0021, button_bootloader_mac_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate Bootloader MAC read: rc=%d", rc);
    this->on_bootloader_mac_read(false, nullptr, 0);
  }
}

void DeviceInfoTask::on_bootloader_mac_read(bool success, const uint8_t *data, uint16_t len) {
  if (success && data != nullptr && len == 6) {
    this->bootloader_mac_ = format_mac(data, false);
    ESP_LOGI(TAG, "Bootloader MAC: %s", this->bootloader_mac_.c_str());

    if (this->bootloader_mac_sensor_) {
      this->bootloader_mac_sensor_->publish_state(this->bootloader_mac_);
    }
  } else {
    ESP_LOGW(TAG, "Failed to read bootloader MAC (skipping)");
  }

  this->read_multiclick_speed();
}

// --- step 6: multiclick speed (also the verification read of the MulticlickTask)

void DeviceInfoTask::read_multiclick_speed() {
  this->step_ = DeviceInfoReadStep::MULTICLICK_READ;

  ESP_LOGV(TAG, "Device info step 6/9: Reading multiclick speed (UUID 35c8...)");

  this->host_->link().gatt_read_char(UUID_MULTICLICK_SPEED_LE, [this](bool ok, const uint8_t *data, uint16_t len) {
    ESP_LOGD(TAG, "config: multiclick: verify_read_callback ok=%d len=%u", ok ? 1 : 0, len);
    if (ok && data != nullptr && len >= 1) {
      uint8_t speed_idx = data[0];
      if (speed_idx > 5) {
        ESP_LOGW(TAG, "Multiclick spec read idx out of range: %u (len=%u)", speed_idx, len);
        speed_idx = 2;
      }
      ESP_LOGV(TAG, "config: multiclick: verify_payload=%02X idx=%u len=%u", speed_idx, speed_idx, len);
      this->on_multiclick_speed_read_(speed_idx);
    } else {
      ESP_LOGW(TAG, "Failed to read multiclick speed via UUID 35c8... (ok=%d len=%u)", ok ? 1 : 0, len);
      if (this->multiclick_ != nullptr && this->multiclick_->handle_read_failed(*this->host_))
        return;
      this->read_mode_flags();
    }
  });
}

void DeviceInfoTask::on_multiclick_speed_read_(uint8_t speed_index) {
  if (this->multiclick_ == nullptr || this->multiclick_->handle_read(speed_index, *this->host_))
    this->read_mode_flags();
}

// --- step 7: mode flags

static int button_mode_flags_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                     struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    if (len >= 1) {
      uint8_t flags = 0;
      ble_hs_mbuf_to_flat(attr->om, &flags, 1, nullptr);
      task->on_mode_flags_read(flags);
    } else {
      ESP_LOGW(TAG, "Invalid mode flags data length: %u", len);
    }
  } else {
    ESP_LOGW(TAG, "Failed to read mode flags: status=%d", error ? error->status : -1);
  }

  return 0;
}

void DeviceInfoTask::read_mode_flags() {
  this->step_ = DeviceInfoReadStep::MODE_FLAGS_READ;

  ESP_LOGV(TAG, "Device info step 7/9: Reading mode flags (0x002B)");

  uint16_t conn_handle = this->host_->link().get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x002B, button_mode_flags_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate mode flags read: rc=%d", rc);
    this->read_max_clicks_();
  }
}

void DeviceInfoTask::on_mode_flags_read(uint8_t flags) {
  if (this->buzzer_ != nullptr)
    this->buzzer_->restore((flags & 0x01) != 0);

  ESP_LOGD(TAG, "device_info: mode_flags=0x%02X buzzer=%s beacon=%s", flags,
           this->buzzer_ != nullptr && this->buzzer_->enabled() ? "ON" : "OFF", this->beacon_->enabled() ? "ON" : "OFF");

  if (this->buzzer_ != nullptr)
    this->buzzer_->publish_state();
  this->host_->task_settings_changed();

  this->read_max_clicks_();
}

// --- step 8: max clicks (skipped)

void DeviceInfoTask::read_max_clicks_() {
  this->step_ = DeviceInfoReadStep::MAX_CLICKS_READ;

  ESP_LOGV(TAG, "Device info step 8/9: Skipping max clicks read (reserved/undocumented on this firmware)");

  this->read_status_();
}

// --- step 9: status

static int button_status_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                 struct ble_gatt_attr *attr, void *arg) {
  auto *task = static_cast<DeviceInfoTask *>(arg);

  if (error->status == 0 && attr != nullptr) {
    uint16_t len = OS_MBUF_PKTLEN(attr->om);
    if (len >= 1) {
      uint8_t status = 0;
      ble_hs_mbuf_to_flat(attr->om, &status, 1, nullptr);
      task->on_status_read(status);
    } else {
      ESP_LOGW(TAG, "Invalid status data length: %u", len);
    }
  } else {
    ESP_LOGW(TAG, "Failed to read status: status=%d", error ? error->status : -1);
  }

  return 0;
}

void DeviceInfoTask::read_status_() {
  this->step_ = DeviceInfoReadStep::STATUS_READ;

  ESP_LOGV(TAG, "Device info step 9/9: Reading status (0x001F)");

  uint16_t conn_handle = this->host_->link().get_conn_handle();

  int rc = ble_gattc_read(conn_handle, 0x001F, button_status_read_cb, this);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to initiate status read: rc=%d", rc);
    this->complete_();
  }
}

void DeviceInfoTask::on_status_read(uint8_t status) {
  this->status_byte_ = status;

  bool buzzer_active = (status & 0x01) != 0;
  bool low_battery = (status & 0x02) != 0;
  bool pairing = (status & 0x04) != 0;

  ESP_LOGD(TAG, "device_info: status=0x%02X buzzer_active=%d low_battery=%d pairing=%d", status, buzzer_active,
           low_battery, pairing);

  if (this->status_sensor_ != nullptr) {
    if (status == 0x00) {
      this->status_sensor_->publish_state("Idle");
    } else {
      char buf[64];
      snprintf(buf, sizeof(buf), "0x%02X", status);
      this->status_sensor_->publish_state(buf);
    }
  }

  this->host_->task_settings_changed();
  this->complete_();
}

void DeviceInfoTask::complete_() {
  this->step_ = DeviceInfoReadStep::COMPLETE;

  ESP_LOGI(TAG, "announce: device_info: success multiclick_ms=%u max_clicks=%u status=0x%02X buzzer=%s beacon=%s",
           this->multiclick_ != nullptr ? MULTICLICK_SPEEDS_MS[this->multiclick_->speed()] : 0, this->max_clicks_,
           this->status_byte_, this->buzzer_ != nullptr && this->buzzer_->enabled() ? "ON" : "OFF",
           this->beacon_->enabled() ? "ON" : "OFF");

  ShellyBluTaskHost *h = this->host_;
  h->task_set_timeout("disconnect_after_device_info", 200, [h]() {
    ESP_LOGD(TAG, "Disconnecting after device info read...");
    h->link().disconnect();
  });
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
