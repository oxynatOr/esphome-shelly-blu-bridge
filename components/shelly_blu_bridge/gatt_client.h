#pragma once

// The simple GATT operations of the bridge: write or read one characteristic found by its 128 bit UUID
// (with its own discovery), and read by UUID with one ATT Read By Type request. One operation at a time;
// callbacks fire from the NimBLE task. The bridge owns it, calls on_link_down() when the link dies and
// answers its questions through GattHost.

#include "shelly_blu_device.h"

#include <cstdint>
#include <functional>
#include <vector>

struct ble_gatt_error;
struct ble_gatt_attr;
struct ble_gatt_chr;

namespace esphome {
namespace shelly_blu_bridge {

class GattHost {
 public:
  virtual ~GattHost() = default;
  virtual uint16_t gatt_conn_handle() const = 0;  // 0xFFFF = no link
  // Runs `fn` on the ESPHome thread after `ms`.
  virtual void gatt_after(uint32_t ms, std::function<void()> &&fn) = 0;
};

class GattClient {
 public:
  explicit GattClient(GattHost &host) : host_(host) {}

  // prefer_no_rsp: write using Write-Without-Response when the characteristic supports it. Needed for
  // chars that apply the value but never send a Write Response (e.g. the SBRC-005B passkey char), where a
  // Write Request would otherwise time out.
  void write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                  bool prefer_no_rsp = false);
  void read_char(const uint8_t uuid128_le[16], GattReadCallback cb);
  // Reads a characteristic value with one ATT Read By Type request (no discovery), so 16-bit UUIDs work too
  // and nothing is left over that could disturb the next operation. At most 255 bytes of the first match.
  void read_uuid16(uint16_t uuid16, GattReadCallback cb);
  void read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb);

  // The link died: whatever was in flight died with it.
  void on_link_down();

  // --- Public for the static NimBLE callbacks ---
  GattHost &host() { return this->host_; }

  // State for the currently pending discovery-based operation.
  struct PendingOp {
    bool active = false;
    bool disc_found = false;  // characteristic handle was found; op issued
    bool disc_in_progress = false;
    bool is_write = false;
    bool prefer_no_rsp = false;  // write via Write-Without-Response when char supports it
    GattWriteCallback write_cb;
    GattReadCallback read_cb;
    std::vector<uint8_t> write_data;
  } op;

  struct PendingReadUuid {
    bool active = false;
    bool got = false;
    uint16_t len = 0;
    uint8_t buf[255] = {};
    GattReadCallback cb;
  } read_uuid;

  // True from the start of a characteristic discovery until its end-of-procedure event arrives. A second
  // operation started while the discovery of the previous one is still finishing used to get that
  // discovery's end-of-procedure event as its own "characteristic not found"; it therefore waits (in 25 ms
  // steps, at most ~2.5 s) until the previous discovery has ended. That goes for a read by UUID too: it uses the
  // same ATT request as the discovery, so NimBLE handed it the discovery's answer and every later read got the
  // value of the one before.
  volatile bool disc_pending = false;

 protected:
  void write_char_(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                   bool prefer_no_rsp, uint8_t attempt);
  void read_char_(const uint8_t uuid128_le[16], GattReadCallback cb, uint8_t attempt);
  void read_by_uuid_start_(const void *uuid, GattReadCallback cb, uint8_t attempt);

  GattHost &host_;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
