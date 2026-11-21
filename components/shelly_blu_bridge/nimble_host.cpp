#include "nimble_host.h"
#include "nimble_includes.h"

#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_bridge";

// One NimBLE host per ESP, so the static callbacks can find their object through one pointer.
static NimbleHost *g_host = nullptr;

// Custom bond-store status callback: refuse to evict existing bonds when the store is
// full. This prevents ble_store_util_status_rr from silently deleting an already-paired
// TRV's bond to make room for a new one. If the store is full, pairing fails with a
// logged error instead. Fix: set CONFIG_BT_NIMBLE_MAX_BONDS >= number of TRV devices.
static int ble_store_status_no_evict(struct ble_store_status_event *event, void *arg) {
  if (event->event_code == BLE_STORE_EVENT_FULL) {
    ESP_LOGE(TAG, "BLE bond store full! Pairing refused to protect existing bonds. "
                  "Increase CONFIG_BT_NIMBLE_MAX_BONDS in sdkconfig.");
    return BLE_HS_ESTORE_CAP;
  }
  return 0;
}

static void nimble_host_task(void *param) {
  ESP_LOGD(TAG, "NimBLE host task started");
  nimble_port_run();
  nimble_port_freertos_deinit();
}

static void on_sync_cb() {
  if (g_host)
    g_host->handle_sync();
}

static void on_reset_cb(int reason) {
  if (g_host)
    g_host->handle_reset(reason);
}

bool NimbleHost::start() {
  g_host = this;

  esp_err_t ret = nimble_port_init();
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "nimble_port_init() failed: %d", ret);
    return false;
  }

  ble_hs_cfg.sync_cb = on_sync_cb;
  ble_hs_cfg.reset_cb = on_reset_cb;

  // Security: LE Secure Connections, Bonding.
  // KEYBOARD_ONLY: we can input a passkey when the peer requires Passkey Entry (MITM).
  // sm_mitm=0: we don't require MITM ourselves, but we cooperate if the peer does.
  // This allows Shelly BLU Button (which requires MITM + passkey 526527) to bond
  // successfully, while TRV and other Just-Works devices are unaffected.
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_KEYBOARD_ONLY;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

  ble_hs_cfg.store_read_cb = ble_store_config_read;
  ble_hs_cfg.store_write_cb = ble_store_config_write;
  ble_hs_cfg.store_delete_cb = ble_store_config_delete;
  ble_hs_cfg.store_status_cb = ble_store_status_no_evict;

  // Preferred MTU — same as real BluGwG3 gateway
  ble_att_set_preferred_mtu(500);

  nimble_port_freertos_init(nimble_host_task);
  ESP_LOGI(TAG, "NimBLE initialized, waiting for sync...");
  return true;
}

void NimbleHost::handle_sync() {
  ESP_LOGD(TAG, "NimBLE synced");
  int rc = ble_hs_util_ensure_addr(0);
  if (rc != 0) {
    ESP_LOGE(TAG, "ble_hs_util_ensure_addr failed: %d", rc);
    return;
  }
  this->synced_ = true;
  this->listener_.on_nimble_synced();
}

void NimbleHost::handle_reset(int reason) {
  ESP_LOGW(TAG, "NimBLE reset (reason=%d)", reason);
  this->synced_ = false;
  this->listener_.on_nimble_reset(reason);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
