#pragma once

// Characteristic discovery by handle range for the flows that still talk to NimBLE directly (buzzer,
// beacon and time sync write through a handle found this way). They move to the UUID calls of
// ShellyBluLink in a later step, and this file goes with them.

#include "shelly_blu_link.h"

#include <cstdint>

namespace esphome {
namespace shelly_blu_bridge {

// Context struct for the generic BLE characteristic discovery callback. Owned by the task that runs the
// discovery; valid for the duration of one discovery call.
//
// Note: deliberately uses a plain function pointer + user_data instead of a C++ pointer-to-member-
// function. On GCC/RISC-V the member-function-pointer representation depends on knowing the complete
// class layout (multiple inheritance), and historic versions have produced miscompiles when the MFP type
// is formed against a forward-declared class. The trampoline pattern sidesteps that entirely.
struct BleCharDiscoveryJob {
  const char *uuid_to_match;
  uint16_t *handle_out;
  void *user_data;
  void (*on_complete)(void *user_data, bool found);
};

// Looks for the characteristic with this UUID (text form) between start_handle and end_handle and stores
// its value handle in *handle_out (0 when not found). on_complete fires once, from the NimBLE task. When
// the discovery cannot even be started the link is disconnected and on_complete never fires.
void discover_characteristic(ShellyBluLink &link, BleCharDiscoveryJob &job, const char *uuid, uint16_t *handle_out,
                             uint16_t start_handle, uint16_t end_handle,
                             void (*on_complete)(void *user_data, bool found), void *user_data);

}  // namespace shelly_blu_bridge
}  // namespace esphome
