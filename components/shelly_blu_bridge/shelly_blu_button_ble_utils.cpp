#include "shelly_blu_ble_utils.h"
#include "esphome/core/log.h"

#include "host/ble_gatt.h"
#include "host/ble_hs.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_btn";

static int ble_char_disc_generic_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error *error,
    const struct ble_gatt_chr *chr,
    void *arg) {
  auto *job = static_cast<BleCharDiscoveryJob *>(arg);

  if (error->status == 0 && chr != nullptr) {
    char uuid_str[BLE_UUID_STR_LEN];
    ble_uuid_to_str(&chr->uuid.u, uuid_str);
    ESP_LOGV(TAG, "ble: discover_char uuid=%s handle=0x%04X props=0x%02X",
             uuid_str, chr->val_handle, chr->properties);
    if (strcmp(uuid_str, job->uuid_to_match) == 0) {
      *job->handle_out = chr->val_handle;
      ESP_LOGD(TAG, "ble: char_found uuid=%s handle=%d", uuid_str, chr->val_handle);
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    bool found = (*job->handle_out != 0);
    ESP_LOGD(TAG, "ble: discovery_complete found=%d handle=%d", (int)found, *job->handle_out);
    job->on_complete(job->user_data, found);
    return 0;
  }

  ESP_LOGE(TAG, "ble: discovery_error status=%d", error->status);
  job->on_complete(job->user_data, false);
  return 0;
}

void discover_characteristic(ShellyBluLink &link, BleCharDiscoveryJob &job, const char *uuid, uint16_t *handle_out,
                             uint16_t start_handle, uint16_t end_handle,
                             void (*on_complete)(void *user_data, bool found), void *user_data) {
  *handle_out = 0;
  job = {uuid, handle_out, user_data, on_complete};

  int rc = ble_gattc_disc_all_chrs(
      link.get_conn_handle(),
      start_handle,
      end_handle,
      ble_char_disc_generic_cb,
      &job);

  if (rc != 0) {
    ESP_LOGE(TAG, "Failed to start characteristic discovery: rc=%d", rc);
    link.disconnect();
  }
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
