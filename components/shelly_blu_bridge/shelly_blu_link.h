#pragma once

// What a device or task may ask of the BLE side: connect, disconnect, read and write characteristics,
// report pairing. The bridge implements it; the point of the interface is that nothing above it needs
// NimBLE headers or the concrete bridge class, so that the logic that uses it can be tested on a host
// with a fake link.

#include "shelly_blu_device.h"

namespace esphome {
namespace shelly_blu_bridge {

class ShellyBluLink {
 public:
  virtual ~ShellyBluLink() = default;

  // Ask for a connection to `device` (queued; it connects when the bridge is free and the device
  // still needs one).
  virtual void request_connection(ShellyBluDevice *device) = 0;
  virtual void disconnect() = 0;
  virtual void delete_bond(const uint8_t *mac) = 0;

  // Characteristic access by UUID (128 bit, little-endian NimBLE byte order). Callbacks fire from the
  // NimBLE task.
  virtual void gatt_write_char(const uint8_t uuid128_le[16], const uint8_t *data, uint16_t len, GattWriteCallback cb,
                               bool prefer_no_rsp = false) = 0;
  virtual void gatt_read_char(const uint8_t uuid128_le[16], GattReadCallback cb) = 0;
  virtual void gatt_read_uuid16(uint16_t uuid16, GattReadCallback cb) = 0;
  virtual void gatt_read_uuid128(const uint8_t uuid128_le[16], GattReadCallback cb) = 0;

  // Pairing outcome, for the pair status sensor and the on_pairing_* triggers.
  virtual void report_pairing_started() = 0;
  virtual void report_pairing_finished(bool success) = 0;

  // Transitional: the flows that still talk to NimBLE directly (fixed-handle reads and writes) need
  // the connection handle and the MTU exchange. They go away when those flows use the UUID calls above.
  virtual uint16_t get_conn_handle() const = 0;
  virtual void exchange_mtu() = 0;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
