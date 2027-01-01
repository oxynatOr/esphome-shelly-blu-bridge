#pragma once

// The rules of the TRV's command queue and of its status poll, without ESPHome or NimBLE (tests/host/test_pure.cpp).

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>

namespace esphome::shelly_blu_trv {

// More than anyone queues by hand; a TRV that is out of reach must not fill the heap.
inline constexpr size_t TRV_QUEUE_MAX = 16;
// Pause after a failed status poll. Without it the next one starts at once and drains the TRV's batteries.
inline constexpr uint32_t TRV_STATUS_RETRY_MS = 60000;
// How long "Start Pairing" keeps trying.
inline constexpr uint32_t TRV_PAIRING_WINDOW_MS = 120000;
// How often the log repeats that the button has to be pressed.
inline constexpr uint32_t TRV_PAIRING_REMINDER_MS = 10000;

// Commands that set one value as a whole: of several waiting ones only the last matters, whatever their parameters.
inline bool trv_last_one_wins(const std::string &method) {
  static const char *const METHODS[] = {"TRV.SetTarget",   "TRV.SetBoost",
                                        "TRV.SetOverride", "TRV.SetPosition",
                                        "TRV.SetExternalTemperature", "Trv.ShowMessage",
                                        "Sys.SetTime",     "Shelly.GetStatus"};
  for (const char *m : METHODS) {
    if (method == m)
      return true;
  }
  return false;
}

// Appends `cmd` (any type with `method` and `params`; an empty method is a step of its own and is never merged) and
// removes the waiting command it replaces. Returns how many waiting commands were dropped because the queue was full.
template<typename Command> size_t trv_queue_push(std::deque<Command> &queue, Command cmd) {
  if (!cmd.method.empty()) {
    const bool last_wins = trv_last_one_wins(cmd.method);
    for (auto it = queue.begin(); it != queue.end();) {
      if (it->method == cmd.method && (last_wins || it->params == cmd.params)) {
        it = queue.erase(it);
      } else {
        ++it;
      }
    }
  }
  size_t dropped = 0;
  while (queue.size() >= TRV_QUEUE_MAX) {
    queue.pop_front();
    dropped++;
  }
  queue.push_back(std::move(cmd));
  return dropped;
}

// The parameters of a command that is sent now. A command can wait for minutes until the TRV is heard: make_params builds
// what must not be that old (the time).
template<typename Command> std::string trv_send_params(const Command &cmd) {
  return cmd.make_params ? cmd.make_params() : cmd.params;
}

// Whether the status is to be read now. `failed` is true when the last poll failed (at `failed_at`).
inline bool trv_status_poll_due(uint32_t now, uint32_t interval_ms, bool ever_read, uint32_t last_read, bool failed,
                                uint32_t failed_at) {
  if (ever_read && now - last_read <= interval_ms)
    return false;
  const uint32_t pause = interval_ms < TRV_STATUS_RETRY_MS ? interval_ms : TRV_STATUS_RETRY_MS;
  return !failed || now - failed_at > pause;
}

}  // namespace esphome::shelly_blu_trv
