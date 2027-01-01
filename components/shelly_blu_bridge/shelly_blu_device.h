#pragma once

// The interface between the bridge and a Shelly BLU device: what a device answers the bridge, the
// model table and the stand-in device for one-shot RPC calls. No NimBLE and no bridge internals.

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "bthome_parser.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

namespace esphome {
class EntityBase;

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

// Forward declaration
class ShellyBluBridge;

// ==================== ShellyBluDevice (abstract base) ====================

// Flags block (0x01) of the Allterco manufacturer data. Bit 4 is set while the device
// advertises in pairing mode.
inline constexpr uint16_t SHELLY_ADV_FLAG_PAIRING_MODE  = 0x0010;

// Model ids from block 0x0B of the same manufacturer data, verified against captures.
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
  {0x0013, "SBMO-103Z",   "Shelly BLU Motion ZB"},
  {0x0015, "SBBT-104CEU", "Shelly BLU Wall Switch 4 ZB"},
  {0x0020, "SBDW-203C",   "Shelly BLU Door/Window Mini ZB"},
  {0x0021, "SBDW-302C",   "Shelly BLU Door/Window Outdoor ZB"},
  {0x000B, "SBWS-90CM",   "Shelly BLU Wall Switch"},
  {0x000C, "SBHT-103C",   "Shelly BLU H&T Gen3"},
};
// Returns nullptr for an id we have no name for — a new model is not an error.
const ShellyModel *shelly_model_by_id(uint16_t id);

// How long the global pair button waits for some device to enter pairing mode. Same order
// of magnitude as the per-device wait: it has to cover walking to the device and holding
// its button, not just the hold.
inline constexpr uint32_t GLOBAL_PAIR_WINDOW_MS = 120000;

// "Name (MAC)" for messages to the user. The name is the one of the entity's sub-device, else the entity's own name
// without what follows the last " - ". Without an entity only the MAC.
std::string device_log_label(const EntityBase *entity, const uint8_t *addr);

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

  // A plain frame from a device that has a key. Its content must not be published; it only shows that
  // the device is awake, which the press gates of pairing and configuration may use.
  virtual void on_unencrypted_frame(const BtHomeData &data) {}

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

  // Called when the connection attempt itself failed: no link came up, so on_connected() and on_disconnected()
  // will not follow.
  virtual void on_connect_failed() {}

  // Called on Status 19 disconnect (0x13). Return true if expected and handled.
  virtual bool on_status_19_disconnect() { return false; }

  // Return true if this device needs an active BLE connection right now
  virtual bool needs_connection() const { return false; }

  // Return true for a device that sends all the time by itself, but rarely. The bridge then connects on the next
  // advertisement (needs_connection() has to stay true until then) and hears the other devices while it waits.
  virtual bool connects_when_heard() const { return false; }
  // How long a second attempt may take that follows directly when the first one missed such a device. 0 = none.
  virtual uint32_t connect_retry_ms() const { return 0; }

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
  // The public address, like a PC does (bleak on Windows, verified against a Bulb Gen3). A static random address made
  // the Bulb answer every RPC characteristic with ATT 0x0E; the Bulb's own log shows our link as "..,2" (random)
  // against "..,1" (public) for the PC that works. A phone uses a resolvable random address, which also works.
  bool use_random_own_addr() const override { return false; }
  bool needs_connection() const override { return active_; }
  void on_connected() override;
  void on_disconnected() override;

 protected:
  bool active_ = false;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
