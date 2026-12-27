#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace shelly_blu_bridge {

// Connection Timeouts
inline constexpr uint32_t IDLE_DISCONNECT_MS = 15000;
// A connection that has been CONNECTED this long gets the scan back. Not at once: the service discovery right after
// the connect is time critical (Button1), and short connections are over before it would matter.
inline constexpr uint32_t SCAN_RESUME_DELAY_MS = 500;
// How long NimBLE tries to connect.
inline constexpr int32_t CONNECT_ATTEMPT_MS = 10000;
// The same for a device that was just heard (connects_when_heard()). The TRV sends in bursts of about a second with
// some 8 s in between: when the attempt misses the rest of the burst, scanning for the next one beats waiting deaf.
inline constexpr int32_t CONNECT_ATTEMPT_HEARD_MS = 2000;
inline constexpr uint32_t RPC_TIMEOUT_MS = 15000;
inline constexpr uint32_t CONNECT_TIMEOUT_MS = 60000;
// How long a disconnect may take before the bridge looks after it. The controller ends a link at the latest with the
// supervision timeout (5 s), so past this something went wrong.
inline constexpr uint32_t DISCONNECT_TIMEOUT_MS = 10000;
// How long the state may claim a link that does not exist before it is reset. Longer than the disconnect handler
// needs, which clears the handle first and settles the state last.
inline constexpr uint32_t LINK_MISSING_GRACE_MS = 2000;
// Whole generic RPC job (connect + discover + call), counted from the moment it starts.
inline constexpr uint32_t RPC_JOB_TIMEOUT_MS = 40000;
// How often RX_CTL is read while waiting for the response on a polling device.
inline constexpr uint32_t RPC_POLL_INTERVAL_MS = 400;
// Pause between connecting to a generic RPC target and the first write.
inline constexpr uint32_t RPC_TARGET_SEND_DELAY_MS = 500;
// How long a generic RPC target gets to ask for the MTU itself before the bridge does (Bulb Gen3 asks after ~0.9 s).
inline constexpr uint32_t RPC_DEVICE_MTU_WAIT_MS = 4000;
inline constexpr uint32_t STATUS_POLL_INTERVAL_MS = 300000;
// Largest RPC response the bridge accepts; the length comes from the device and sizes a heap buffer.
inline constexpr uint32_t RPC_MAX_RESPONSE_BYTES = 16384;

// Limits of the queues that hand data from the NimBLE task to loop(). They only fill up when
// loop() stalls; past the limit the oldest entry goes, so a hung loop cannot eat the heap.
inline constexpr size_t BTHOME_QUEUE_MAX = 64;
inline constexpr size_t NOTIFY_QUEUE_MAX = 16;

}  // namespace shelly_blu_bridge
}  // namespace esphome