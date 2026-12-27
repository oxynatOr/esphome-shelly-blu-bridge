// Host-test stub for the NimBLE host API: only what connection_manager.cpp uses. The functions are defined by the
// test, which plays the controller.
#pragma once

#include <cstdint>

#define BLE_HS_EALREADY 2
#define BLE_HS_EINVAL 3
#define BLE_HS_ENOTCONN 7
#define BLE_HS_ECONTROLLER 12
#define BLE_HS_EDONE 14
#define BLE_HS_EBUSY 15
#define BLE_HS_ENOTSYNCED 22
#define BLE_HS_FOREVER INT32_MAX
#define BLE_OWN_ADDR_PUBLIC 0
#define BLE_OWN_ADDR_RANDOM 1
#define BLE_ADDR_PUBLIC 0
#define BLE_ERR_REM_USER_CONN_TERM 0x13
#define BLE_STORE_OBJ_TYPE_OUR_SEC 1
#define MYNEWT_VAL(x) 10

struct ble_addr_t {
  uint8_t type;
  uint8_t val[6];
};
struct ble_gap_event;
using ble_gap_event_fn = int(struct ble_gap_event *event, void *arg);

struct ble_gap_disc_params {
  uint16_t itvl, window;
  uint8_t filter_policy, limited, passive, filter_duplicates;
};
struct ble_gap_conn_params {
  uint16_t scan_itvl, scan_window, itvl_min, itvl_max, latency, supervision_timeout, min_ce_len, max_ce_len;
};
union ble_store_key {
  struct {
    ble_addr_t peer_addr;
  } sec;
};
union ble_store_value {
  int unused;
};

int ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms, const ble_gap_disc_params *params, ble_gap_event_fn *cb,
                 void *arg);
int ble_gap_disc_cancel();
int ble_gap_connect(uint8_t own_addr_type, const ble_addr_t *peer, int32_t duration_ms,
                    const ble_gap_conn_params *params, ble_gap_event_fn *cb, void *arg);
int ble_gap_conn_cancel();
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason);
int ble_hs_id_gen_rnd(int nrpa, ble_addr_t *out);
int ble_hs_id_set_rnd(const uint8_t *rnd);
int ble_store_read(int type, const ble_store_key *key, ble_store_value *value);
int ble_store_util_delete_peer(const ble_addr_t *peer);
int ble_store_util_bonded_peers(ble_addr_t *out, int *num, int max);
