#pragma once

// The global pairing window ("pair whatever device is asking"): the window itself, the list of unknown
// devices seen in pairing mode, the winner of the race, and the started/finished reports. It knows nothing
// of NimBLE: the bridge feeds it what the scan callback saw (report_unknown_device, claim) and calls run()
// from loop().

#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/helpers.h"
#include "shelly_blu_device.h"

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace esphome {
namespace shelly_blu_bridge {

class PairingCoordinator {
 public:
  void set_status_sensor(text_sensor::TextSensor *s) { this->status_sensor_ = s; }
  template<typename F> void add_on_started_callback(F &&cb) { this->started_cb_.add(std::forward<F>(cb)); }
  template<typename F> void add_on_finished_callback(F &&cb) { this->finished_cb_.add(std::forward<F>(cb)); }

  // Opens the window; false when it is already open. (The bridge reports the start of the run afterwards.)
  bool open_window();
  bool window_open() const { return this->window_open_.load(); }

  // Fires once when a run begins, whoever started it. Further starts are ignored until it has finished.
  void report_started();
  // Fires at the end of any provisioning run, from whichever device, plus for the outcomes only the
  // coordinator can see (a window that expired).
  void report_finished(bool success);

  // From the NimBLE task: an advertisement of a configured device that raises the pairing flag (first one
  // wins), and one whose MAC matches no configured device.
  void claim(ShellyBluDevice *device, uint16_t model_id);
  void report_unknown_device(const uint8_t *addr, uint16_t model_id);

  // From loop(): names unknown devices, hands the winner to its provisioning, closes an expired window.
  void run();

 protected:
  void publish_status_(const char *status);
  void close_window_(const char *status);
  void drain_unknown_queue_();

  struct UnknownDevice {
    uint8_t addr[6];
    uint16_t model_id;
  };

  text_sensor::TextSensor *status_sensor_{nullptr};
  LazyCallbackManager<void()> started_cb_;
  LazyCallbackManager<void(bool)> finished_cb_;
  bool active_{false};  // between report_started() and report_finished()
  // Read by the NimBLE task (scan callback), written by the main loop.
  std::atomic<bool> window_open_{false};
  uint32_t window_until_ms_{0};

  // Written by the NimBLE task (claim), taken by the main loop (run). Both fields move together under the mux.
  ShellyBluDevice *pending_device_{nullptr};
  uint16_t pending_model_{0};

  // Unknown devices seen in pairing mode during the current window. The NimBLE task only queues them (bounded,
  // under the mux); the dedupe list below belongs to the ESPHome loop alone. They are logged from the loop rather
  // than the NimBLE task so the lines do not carry the bold red task marker.
  static constexpr size_t UNKNOWN_QUEUE_MAX = 16;
  portMUX_TYPE unknown_mux_ = portMUX_INITIALIZER_UNLOCKED;
  std::deque<UnknownDevice> unknown_queue_;
  std::vector<UnknownDevice> unknown_reported_;  // main loop only
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
