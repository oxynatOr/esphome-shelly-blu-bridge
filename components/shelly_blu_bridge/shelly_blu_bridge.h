#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/core/helpers.h"
#include "esphome/components/button/button.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "bthome_parser.h"
#include "thread_check.h"

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include <atomic>
#include <string>
#include <deque>
#include <functional>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstring>

// NimBLE forward declarations
struct ble_gap_event;

namespace esphome {
namespace shelly_blu_bridge {

using RpcCallback       = std::function<void(bool success, const std::string &result)>;
using GattWriteCallback = std::function<void(bool success)>;
using GattReadCallback  = std::function<void(bool success, const uint8_t *data, uint16_t len)>;

// Generates a Home Assistant momentary-button wrapper that forwards press_action()
// to DEVICE_TYPE::METHOD(). Macro (not template) is deliberate: pointer-to-member-
// function template params miscompile during static init on ESP32-C5 (RISC-V).
// Use sites must include esphome/components/button/button.h.
#define SHELLY_BLU_DEVICE_ACTION_BUTTON(NAME, DEVICE_TYPE, METHOD)             \
  class NAME : public button::Button, public Component {                   \
   public:                                                                 \
    void dump_config() override {}                                         \
    void set_button_device(DEVICE_TYPE *device) { device_ = device; }      \
   protected:                                                              \
    void press_action() override { if (device_) device_->METHOD(); }       \
    DEVICE_TYPE *device_ = nullptr;                                        \
  };

struct PendingRpc {
  uint32_t id;
  RpcCallback callback;
  uint32_t sent_at;
};

enum class BridgeState {
  IDLE,
  SCANNING,
  CONNECTING,
  ENCRYPTING,
  DISCOVERING,
  SUBSCRIBING,
  CONNECTED,
  DISCONNECTING,
  ERROR,
};

const char *bridge_state_to_str(BridgeState state);

// Forward declaration
class ShellyBluBridge;

// ==================== ShellyBluDevice (abstract base) ====================

// Flags block (0x01) of the Allterco manufacturer data. Bit 4 is set while the device
// advertises in pairing mode; see local/_logs/Shelly BLU Door Window/SPEC.md section 3.
inline constexpr uint16_t SHELLY_ADV_FLAG_DISCOVERABLE  = 0x0001;
inline constexpr uint16_t SHELLY_ADV_FLAG_PAIRING_MODE  = 0x0010;

// Model ids from block 0x0B of the same manufacturer data. Transcribed from the verified
// capture tooling (local/_logs/Shelly BLU Door Window/bthome_sbdw.py and the SBRC equivalent).
// Note 0x0006 and 0x0007 are different products, not EU/US variants of one: 0x0006 is the
// Wall Switch 4, 0x0007 the RC Button 4.
struct ShellyModel {
  uint16_t    id;
  const char *sku;
  const char *name;
};
inline constexpr ShellyModel SHELLY_MODELS[] = {
  {0x0001, "SBBT-002C",   "Shelly BLU Button1"},
  {0x0002, "SBDW-002C",   "Shelly BLU Door/Window"},
  {0x0003, "SBHT-003C",   "Shelly BLU H&T"},
  {0x0005, "SBMO-003Z",   "Shelly BLU Motion"},
  {0x0006, "SBBT-004CEU", "Shelly BLU Wall Switch 4"},
  {0x0007, "SBBT-004CUS", "Shelly BLU RC Button 4"},
  {0x0008, "SBTR-001AEU", "Shelly BLU TRV"},
  {0x0009, "SBRC-005B",   "Shelly BLU Remote Control ZB"},
  {0x0011, "SBHT-203C",   "Shelly BLU H&T ZB"},
  {0x0015, "SBBT-104CEU", "Shelly BLU Wall Switch 4 ZB"},
  {0x000B, "SBWS-90CM",   "Shelly BLU Wall Switch"},
  {0x000C, "SBHT-103C",   "Shelly BLU H&T Gen3"},
};
// Returns nullptr for an id we have no name for — a new model is not an error.
const ShellyModel *shelly_model_by_id(uint16_t id);

// How long the global pair button waits for some device to enter pairing mode. Same order
// of magnitude as the per-device wait: it has to cover walking to the device and holding
// its button, not just the hold.
inline constexpr uint32_t GLOBAL_PAIR_WINDOW_MS = 120000;

class ShellyBluDevice {
 public:
  virtual ~ShellyBluDevice() = default;

  void set_mac_address(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t f) {
    peer_addr_[0] = f; peer_addr_[1] = e; peer_addr_[2] = d;
    peer_addr_[3] = c; peer_addr_[4] = b; peer_addr_[5] = a;
  }
  bool matches_mac(const uint8_t *addr) const { return memcmp(peer_addr_, addr, 6) == 0; }
  const uint8_t *get_mac() const { return peer_addr_; }
  void set_addr_type(uint8_t addr_type) { peer_addr_type_ = addr_type; }
  uint8_t get_addr_type() const { return peer_addr_type_; }

  // Wall-clock (millis()) of the most recent matching scan advertisement,
  // or 0 if this device has never been seen since boot. Used by RC4
  // provisioning fallback to diagnose connect failures.
  void set_last_adv_seen_ms(uint32_t ms) { last_adv_seen_ms_ = ms; }
  uint32_t get_last_adv_seen_ms() const { return last_adv_seen_ms_; }

  void set_bridge(ShellyBluBridge *bridge) { bridge_ = bridge; }

  // Called from scan when this device's BTHome advertisement is seen
  virtual void on_bthome_data(const BtHomeData &data) {}

  // Called from scan with the flags block of the Allterco manufacturer data
  // (MFID 0x0BA9, block 0x01). Bit 4 means the device is in pairing mode and will
  // hold a connection; outside pairing mode a Shelly BLU drops it again right away.
  virtual void on_shelly_adv_flags(uint16_t flags) {}

  // Called when BLE connection + encryption + CCCD subscription is fully established
  virtual void on_connected() {}

  // Optional 16-byte AES-128 key for BTHome advertisement decryption.
  // Returns nullptr if no key is set (unencrypted device).
  virtual const uint8_t *get_encryption_key() const { return nullptr; }

  // Return false to skip BLE encryption on connect (e.g. read phase after provisioning).
  virtual bool needs_encryption() const { return true; }

  // Return true while a fresh bond is being created (provisioning BOND phase).
  // Lets the bridge suppress the "bond missing" warning, which is expected here.
  virtual bool is_bonding() const { return false; }

  // Return false for devices that don't use the mOS RPC channel (e.g. button provisioning).
  // The bridge then skips service/char discovery and CCCD subscription, calling on_connected()
  // directly after encryption is established.
  virtual bool needs_rpc_channel() const { return true; }

  // Connect with a random own address instead of the public one, as a phone does.
  virtual bool use_random_own_addr() const { return false; }

  // Return true to skip the RX_CTL notification subscription and poll it instead. That is what
  // the official Shelly app does on devices that are configured without pairing (verified in a
  // Bulb Gen3 capture: no CCCD write, only reads of RX_CTL until it holds a length).
  virtual bool rpc_poll_response() const { return false; }

  // Entry point for the global pair button. Declared here rather than on ShellyBluButton
  // so the bridge can start provisioning on a device it matched by MAC, without knowing
  // which model it is. Devices that cannot be provisioned leave it as a no-op.
  virtual void start_provisioning() {}

  // Called when BLE connection is terminated
  virtual void on_disconnected() {}

  // Called on Status 19 disconnect (0x13). Return true if expected and handled.
  virtual bool on_status_19_disconnect() { return false; }

  // Return true if this device needs an active BLE connection right now
  virtual bool needs_connection() const { return false; }

  // Return the BLE SMP passkey to inject when the peer requests Passkey Entry.
  // Return 0 for devices that use Just Works (no passkey needed).
  virtual uint32_t get_ble_passkey() const { return 0; }
  // Where that passkey came from, for the log. A wrong PIN fails the bond with nothing
  // else to go on, so it matters which of the possible sources supplied it.
  virtual const char *ble_passkey_source() const { return "device"; }

  // GATT handles — override in device subclass if firmware uses non-default values
  virtual uint16_t get_handle_data() const { return 38; }
  virtual uint16_t get_handle_rx()   const { return 40; }
  virtual uint16_t get_handle_cccd() const { return 41; }
  virtual uint16_t get_handle_tx()   const { return 43; }

  // Access to bridge (for callbacks)
  ShellyBluBridge *get_bridge() const { return bridge_; }

 protected:
  uint8_t peer_addr_[6] = {};
  uint8_t peer_addr_type_ = 0;  // BLE_ADDR_PUBLIC default
  uint32_t last_adv_seen_ms_ = 0;  // 0 = never seen since boot
  ShellyBluBridge *bridge_ = nullptr;
};

// ==================== ShellyBluRpcTarget ====================

// Stand-in device for one-shot RPC calls to a device that is not configured in YAML
// (see ShellyBluBridge::rpc_call). It connects without bonding or encryption, which is how
// the official app provisions e.g. the Bulb Gen3 WiFi, and lets the bridge do the rest.
class ShellyBluRpcTarget : public ShellyBluDevice {
 public:
  void set_active(bool active) { active_ = active; }
  bool needs_encryption() const override { return false; }
  bool rpc_poll_response() const override { return true; }
  bool use_random_own_addr() const override { return true; }
  bool needs_connection() const override { return active_; }
  void on_connected() override;
  void on_disconnected() override;

 protected:
  bool active_ = false;
};

// ==================== ShellyBluBridge ====================

class ShellyBluBridge : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

  // --- Device management ---
  void register_device(ShellyBluDevice *device) {
    device->set_bridge(this);
    devices_.push_back(device);
  }

  // Called by devices when they have work to do (commands queued, pairing needed, …)
  void request_connection(ShellyBluDevice *device);

  // --- Global pairing ---
  // Opens a window in which the first device seen advertising pairing mode gets
  // provisioned, whichever one that is. Pressing this while a device is already in
  // pairing mode starts immediately, so both orders work: button first, or device first.
  void start_global_pairing();
  void set_pair_status_sensor(text_sensor::TextSensor *s) { pair_status_sensor_ = s; }

  // Fires at the end of any provisioning run, from whichever device, plus for the outcomes
  // only the bridge can see — a pairing window that expired with nothing in pairing mode,
  // for instance, never reaches a device at all. With the global pair button there is no
  // way to know in advance which device's trigger to hook, so this is the one that works.
  template<typename F> void add_on_pairing_finished_callback(F &&cb) {
    pairing_finished_cb_.add(std::forward<F>(cb));
  }
  // Called by devices from their own terminal paths.
  void report_pairing_finished(bool success);

  // Fires once when a pairing run begins, whoever started it: the global pair button (from
  // Home Assistant or a physical button) or one device's own provisioning button. Further
  // starts are ignored until the run has finished, so an indicator is not restarted when the
  // global window hands over to the device it picked.
  template<typename F> void add_on_pairing_started_callback(F &&cb) {
    pairing_started_cb_.add(std::forward<F>(cb));
  }
  // Called by start_global_pairing() and by devices when they begin provisioning.
  void report_pairing_started();

  // --- RPC transport (call from on_connected() and RPC callbacks) ---
  void send_rpc(const std::string &method, const std::string &params, RpcCallback callback = nullptr);

  // --- Generic one-shot RPC to any Shelly device ---
  // Connects to `mac` (big-endian, as written: aa:bb:cc:dd:ee:ff -> {0xaa,...}) without
  // bonding, sends one RPC, hands the raw response JSON to `callback` and disconnects.
  // Calls are queued and run one after another. `params` is a JSON object or empty.
  // `callback` gets success=false with a short reason in `result` when it did not work.
  void rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params,
                RpcCallback callback);
  // Called by ShellyBluRpcTarget.
  void on_rpc_target_connected();
  void on_rpc_target_disconnected();

  // --- Connection control ---
  void disconnect();
  void delete_bond(const uint8_t *mac);
  void request_bond_delete_on_disconnect() { pending_delete_bond_ = true; }

  // --- State access ---
  BridgeState get_state() const { return state_; }
  uint16_t get_conn_handle() const { return conn_handle_; }
  uint16_t get_negotiated_mtu() const { return negotiated_mtu_; }

  // --- Simple GATT char access (for non-RPC devices, e.g. button provisioning) ---
  // Discovers a characteristic by 128-bit UUID (little-endian NimBLE byte order),
  // then writes / reads. Callbacks fire from the NimBLE task.
  // prefer_no_rsp: write using Write-Without-Response when the characteristic supports it.
  // Needed for chars that apply the value but never send a Write Response (e.g. the
  // SBRC-005B passkey char), where a Write Request would otherwise time out.
  void gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                       bool prefer_no_rsp = false);
  void gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb);
  // Reads a characteristic value with one ATT Read By Type request (no discovery), so 16-bit UUIDs
  // work too and nothing is left over that could disturb the next operation. The callback fires once,
  // from the NimBLE task, when the request has finished; success=false when nothing matched.
  // At most 255 bytes of the first match are returned.
  void gatt_read_uuid16(uint16_t uuid16, GattReadCallback cb);
  void gatt_read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb);
  struct PendingReadUuid {
    bool active = false;
    bool got = false;
    uint16_t len = 0;
    uint8_t buf[255] = {};
    GattReadCallback cb;
  } pending_read_uuid_;
  // A second operation started while the discovery of the previous one is still finishing used to
  // get that discovery's end-of-procedure event as its own "characteristic not found". The next
  // operation therefore waits (in 25 ms steps, at most ~2.5 s) until the previous discovery has ended.
  void gatt_write_char_(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                        bool prefer_no_rsp, uint8_t attempt);
  void gatt_read_char_(const uint8_t uuid128_le[16], GattReadCallback cb, uint8_t attempt);
  // True from the start of a characteristic discovery until its end-of-procedure event arrives.
  volatile bool gatt_disc_pending_ = false;

  // Returns false when the active device does not require RPC service setup.
  bool active_device_needs_rpc_channel() const {
    return !active_device_ || active_device_->needs_rpc_channel();
  }

  // State for the currently pending simple GATT operation (public so static callbacks can access it).
  struct PendingGattOp {
    bool active     = false;
    bool disc_found = false;   // characteristic handle was found; op issued
    bool disc_in_progress = false;
    bool is_write   = false;
    bool prefer_no_rsp = false;  // write via Write-Without-Response when char supports it
    GattWriteCallback          write_cb;
    GattReadCallback           read_cb;
    std::vector<uint8_t>       write_data;
  } pending_gatt_op_;

  // --- NimBLE callbacks (public — called from static C callbacks) ---
  int on_gap_event(struct ble_gap_event *event);
  void on_nimble_sync();
  void on_nimble_reset(int reason);
  void nimble_exchange_mtu_();
  void nimble_discover_services_();
  void nimble_subscribe_notifications_();
  void on_cccd_subscribed_();
  void queue_notify_(uint16_t handle, const std::string &data);

  // --- Public state for static GATT callbacks ---
  // Atomic, not volatile: the NimBLE task clears rx_accumulated_ and then drops this flag, and
  // loop() restarts a read as soon as it sees the flag down. Needs the ordering, not just visibility.
  std::atomic<bool> rpc_read_in_flight_{false};
  uint32_t expected_response_len_ = 0;
  std::string rx_accumulated_;
  uint16_t rpc_svc_start_ = 0;
  uint16_t rpc_svc_end_ = 0;
  std::string &get_pending_tx_frame() { return pending_tx_frame_; }
  // RX_CTL polling (devices with rpc_poll_response()); also touched by static callbacks
  volatile bool rpc_tx_done_ = false;
  volatile bool rx_poll_in_flight_ = false;
  uint8_t tx_ctl_retries_ = 0;
  uint16_t rpc_diag_handle_ = 0;
  uint8_t rpc_diag_step_ = 0;
  void rpc_diag_next_();
  void on_tx_ctl_failed_(int status);

  // Also needed by static callbacks
  void set_state_(BridgeState new_state);
  ShellyBluDevice *active_device_ = nullptr;

  // Runtime GATT handles (initialized from active device, updated by discovery)
  uint16_t current_handle_data_ = 38;
  uint16_t current_handle_rx_   = 40;
  uint16_t current_handle_cccd_ = 41;
  uint16_t current_handle_tx_   = 43;
  void set_handle_data(uint16_t h) { current_handle_data_ = h; }
  void set_handle_rx(uint16_t h)   { current_handle_rx_   = h; }
  void set_handle_cccd(uint16_t h) { current_handle_cccd_ = h; }
  void set_handle_tx(uint16_t h)   { current_handle_tx_   = h; }
  uint16_t get_handle_data() const { return current_handle_data_; }
  uint16_t get_handle_rx()   const { return current_handle_rx_;   }
  uint16_t get_handle_cccd() const { return current_handle_cccd_; }
  uint16_t get_handle_tx()   const { return current_handle_tx_;   }

 protected:
  void disconnect_();
  void check_idle_timeout_();
  void nimble_start_scan_();
  void nimble_connect_(ShellyBluDevice *device);
  void connect_next_in_queue_();
  void drain_adv_queue_();

  void send_rpc_frame_(const std::string &frame);
  void write_tx_ctl_();
  void rpc_send_current_();
  std::string build_rpc_frame_(const std::string &method, const std::string &params);
  void dispatch_rpc_response_(const std::string &json);

  // Bond management and diagnostics
  bool check_bond_exists(const uint8_t *mac);
  void log_all_bonds();

  // NimBLE state
  uint16_t conn_handle_ = 0xFFFF;
  uint32_t connection_generation_ = 0;  // Incremented each connection to detect stale callbacks
  volatile bool nimble_synced_ = false;
  volatile bool scan_active_ = false;
  uint16_t negotiated_mtu_ = 23;
  std::string pending_tx_frame_;
  bool pending_delete_bond_ = false;

  // Notification queue (NimBLE task → ESPHome loop). Both sides are tasks, never an ISR, so a
  // mutex is enough and lets the push allocate. loop() swaps the whole queue out under the lock
  // and works through it unlocked: device callbacks call back into the bridge.
  Mutex notify_mutex_;
  std::deque<std::pair<uint16_t, std::string>> notify_queue_;
  uint32_t notify_dropped_ = 0;  // guarded by notify_mutex_

  // BTHome queue (NimBLE task → ESPHome loop)
  // One advertisement of a configured device, as the NimBLE task saw it. loop() hands it to the device:
  // the flags, the BTHome frame, and the decision to connect all run there.
  struct PendingBtHome {
    ShellyBluDevice *device;
    BtHomeData data;
    bool     has_data  = false;  // data holds a decoded or MIC-failed BTHome frame
    bool     has_flags = false;  // the Allterco manufacturer data carried flags
    uint16_t flags     = 0;
    uint8_t  addr_type = 0;
    uint32_t seen_ms   = 0;
#ifdef SHELLY_BLU_THREAD_CHECKS
    uint32_t enq_us = 0;  // when the NimBLE task queued it, for the wait measurement
#endif
  };
  Mutex bthome_mutex_;
  std::deque<PendingBtHome> bthome_queue_;
  uint32_t bthome_dropped_ = 0;  // guarded by bthome_mutex_

  // State machine
  BridgeState state_ = BridgeState::IDLE;
  uint32_t state_entered_at_ = 0;
  uint32_t last_activity_ = 0;

  // RPC tracking
  uint32_t next_rpc_id_ = 1;
  std::vector<PendingRpc> pending_rpcs_;

  // --- Generic RPC jobs ---
  // The queue and the bookkeeping live on the ESPHome thread. rpc_cur_ is the running job and
  // is the only part the NimBLE task touches (result of the call), while the job is active.
  // Callbacks to the user are always deferred to the ESPHome thread.
  struct RpcJob {
    uint8_t mac[6];
    std::string method;
    std::string params;
    RpcCallback callback;
    bool has_result = false;
    bool result_ok = false;
    std::string result;
  };
  void start_next_rpc_job_();
  // Safe from any thread; the work is deferred. No-op when `seq` is not the running job.
  void finish_rpc_job_(uint32_t seq, bool ok, const std::string &result);
  void poll_rx_ctl_();
  std::deque<RpcJob> rpc_queue_;
  RpcJob rpc_cur_;
  volatile bool rpc_job_active_ = false;
  volatile bool rpc_timed_out_ = false;
  volatile bool rpc_waiting_adv_ = false;  // job started, target not heard yet
  static constexpr uint8_t RPC_SEEN_MAX = 8;
  uint8_t rpc_seen_[RPC_SEEN_MAX][6] = {};  // devices already reported while waiting
  uint8_t rpc_seen_count_ = 0;
  volatile uint32_t rpc_job_seq_ = 0;
  uint32_t rpc_job_started_ms_ = 0;
  uint32_t last_rx_poll_ms_ = 0;
  ShellyBluRpcTarget rpc_target_;

  // --- Global pairing window ---
  void publish_pair_status_(const char *status);
  void close_pairing_window_(const char *status);
  // Called from the NimBLE task for an advertisement whose MAC matches no configured
  // device. Does nothing unless the pairing window is open.
  void report_unknown_device_(const uint8_t *addr, uint16_t model_id);
  void drain_unknown_queue_();
  // Records the winner of the race. Called from the NimBLE task, so it only stores the
  // pointer; loop() does the actual work on the ESPHome thread.
  void claim_pairing_window_(ShellyBluDevice *device, uint16_t model_id);

  ShellyBluDevice *pending_pair_device_ = nullptr;
  uint16_t         pending_pair_model_  = 0;

  text_sensor::TextSensor *pair_status_sensor_ = nullptr;
  LazyCallbackManager<void()> pairing_started_cb_;
  LazyCallbackManager<void(bool)> pairing_finished_cb_;
  bool pairing_active_ = false;  // between report_pairing_started() and report_pairing_finished()
  bool     pairing_window_open_     = false;
  uint32_t pairing_window_until_ms_ = 0;

  // Unknown devices seen in pairing mode during the current window. Reported once each,
  // and handed to the ESPHome loop rather than logged from the NimBLE task so the lines
  // do not carry the bold red task marker.
  struct UnknownDevice {
    uint8_t  addr[6];
    uint16_t model_id;
  };
  portMUX_TYPE unknown_mux_ = portMUX_INITIALIZER_UNLOCKED;
  std::deque<UnknownDevice> unknown_queue_;
  std::vector<UnknownDevice> unknown_reported_;

  // Registered devices and connection management
  std::vector<ShellyBluDevice *> devices_;
  // Touched by request_connection() (loop) and connect_next_in_queue_() (also the NimBLE task, on a
  // disconnect). The lock covers the queue operations only, never a call out of the bridge.
  Mutex connection_mutex_;
  std::deque<ShellyBluDevice *> connection_queue_;
  bool connection_queue_empty_() {
    LockGuard guard(this->connection_mutex_);
    return this->connection_queue_.empty();
  }
};

// The bridge's first entity: one button for "pair whatever device is asking", instead of
// one per device. Uses the same macro as the per-device buttons so shared.py's
// register_optional_button (which calls set_button_device) works unchanged.
SHELLY_BLU_DEVICE_ACTION_BUTTON(ShellyBluPairButton, ShellyBluBridge, start_global_pairing)


// ==================== Automation actions ====================

// Minimal JSON string escaping for values that come from the user (SSID, password).
inline std::string json_escape(const std::string &in) {
  std::string out;
  out.reserve(in.size() + 8);
  for (char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if ((unsigned char) c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", (unsigned) (unsigned char) c);
          out += buf;
        } else {
          out += c;
        }
    }
  }
  return out;
}

// "AA:BB:CC:DD:EE:FF" -> 6 bytes. Accepts ':' or '-' separators.
inline bool parse_mac_string(const std::string &s, uint8_t out[6]) {
  unsigned v[6];
  char tail = 0;
  if (sscanf(s.c_str(), "%2x%*1[:-]%2x%*1[:-]%2x%*1[:-]%2x%*1[:-]%2x%*1[:-]%2x%c", &v[0], &v[1], &v[2], &v[3],
             &v[4], &v[5], &tail) != 6)
    return false;
  for (int i = 0; i < 6; i++) out[i] = (uint8_t) v[i];
  return true;
}

// shelly_blu_bridge.rpc_call: any RPC method on any Shelly device reachable over BLE.
template<typename... Ts> class RpcCallAction : public Action<Ts...>, public Parented<ShellyBluBridge> {
 public:
  TEMPLATABLE_VALUE(std::string, mac)
  TEMPLATABLE_VALUE(std::string, method)
  TEMPLATABLE_VALUE(std::string, params)

 public:
  void set_success_trigger(Trigger<std::string> *t) { this->success_ = t; }
  void set_error_trigger(Trigger<std::string> *t) { this->error_ = t; }

  void play(const Ts &...x) override {
    uint8_t mac[6];
    if (!parse_mac_string(this->mac_.value(x...), mac)) {
      if (this->error_ != nullptr) this->error_->trigger("invalid mac address");
      return;
    }
    this->start_(mac, this->method_.value(x...), this->params_.value(x...));
  }

 protected:
  void start_(const uint8_t *mac, const std::string &method, const std::string &params) {
    Trigger<std::string> *ok_t = this->success_;
    Trigger<std::string> *err_t = this->error_;
    this->parent_->rpc_call(mac, method, params, [ok_t, err_t](bool ok, const std::string &result) {
      Trigger<std::string> *t = ok ? ok_t : err_t;
      if (t != nullptr) t->trigger(result);
    });
  }
  Trigger<std::string> *success_{nullptr};
  Trigger<std::string> *error_{nullptr};
};

// shelly_blu_bridge.wifi_setup: WiFi.SetConfig, the call the official app makes to put a
// Gen3 device on a network over BLE.
template<typename... Ts> class WifiSetupAction : public RpcCallAction<Ts...> {
 public:
  TEMPLATABLE_VALUE(std::string, ssid)
  TEMPLATABLE_VALUE(std::string, password)

 public:
  void play(const Ts &...x) override {
    uint8_t mac[6];
    if (!parse_mac_string(this->mac_.value(x...), mac)) {
      if (this->error_ != nullptr) this->error_->trigger("invalid mac address");
      return;
    }
    // The password is built into the frame here and never logged by the bridge.
    std::string params = "{\"config\":{\"sta\":{\"enable\":true,\"ssid\":\"" + json_escape(this->ssid_.value(x...)) + "\"";
    std::string password = this->password_.value(x...);
    if (!password.empty()) params += ",\"pass\":\"" + json_escape(password) + "\"";
    params += ",\"roam_interval\":900}}}";
    this->start_(mac, "WiFi.SetConfig", params);
  }
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
