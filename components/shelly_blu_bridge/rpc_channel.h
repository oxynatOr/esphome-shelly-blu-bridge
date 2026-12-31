#pragma once

// mOS RPC over GATT: the framing, the pending calls, the read and write callbacks of the transport, and
// the generic one-shot RPC jobs (rpc_call, wifi_setup). The bridge owns it, feeds it what the connection
// does (connect, disconnect, notifications, scan results) and answers its questions through RpcHost.

#include "esphome/core/helpers.h"
#include "shelly_blu_device.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace esphome {
namespace shelly_blu_bridge {

struct PendingRpc {
  uint32_t id;
  std::string method;  // for the log
  RpcCallback callback;
  uint32_t sent_at;
  uint32_t link_gen;  // which connection it was sent on (RpcChannel::link_gen_)
};

// What the channel needs from the bridge. Named host_* so they cannot clash with the bridge's own methods.
class RpcHost {
 public:
  virtual ~RpcHost() = default;
  virtual uint16_t host_conn_handle() const = 0;  // 0xFFFF = no link
  virtual bool host_is_connected() const = 0;     // state is CONNECTED
  virtual bool host_is_idle() const = 0;          // state is IDLE
  virtual ShellyBluDevice *host_active_device() const = 0;
  virtual uint16_t host_handle_tx() const = 0;
  virtual uint16_t host_handle_data() const = 0;
  virtual uint16_t host_handle_rx() const = 0;
  // A notification-shaped event for loop() (the data a read produced).
  virtual void host_queue_notify(uint16_t handle, const std::string &data) = 0;
  virtual void host_touch_activity() = 0;
  virtual void host_set_timeout(const char *name, uint32_t ms, std::function<void()> &&fn) = 0;
  virtual void host_defer(std::function<void()> &&fn) = 0;
  virtual void host_disconnect() = 0;
  virtual void host_request_connection(ShellyBluDevice *device) = 0;
  virtual void host_start_scan() = 0;
  // Takes a device that never got to connect out of the connection queue.
  virtual void host_drop_queued(ShellyBluDevice *device) = 0;
};

class RpcChannel {
 public:
  RpcChannel(RpcHost &host, ShellyBluBridge *bridge) : host_(host), bridge_(bridge) {}

  // --- The transport (devices call it from on_connected() and from RPC callbacks) ---
  void send_rpc(const std::string &method, const std::string &params, RpcCallback callback);
  bool has_pending() const { return !this->pending_.empty(); }

  // --- Generic one-shot RPC to any Shelly device ---
  void rpc_call(const uint8_t mac[6], const std::string &method, const std::string &params, RpcCallback callback);
  ShellyBluRpcTarget &target() { return this->target_; }
  bool target_is(const ShellyBluDevice *device) const { return device == &this->target_; }
  bool job_active() const { return this->job_active_; }
  uint32_t job_seq() const { return this->job_seq_; }
  // The scan: the target was heard / a device that is not the target was (reported once each).
  bool waiting_for_target() const { return this->waiting_adv_; }
  void target_seen(uint8_t addr_type, uint32_t now_ms);
  bool note_other_device(const uint8_t *addr);  // true the first time this address is noted
  // ShellyBluRpcTarget events.
  void on_target_connected();
  void on_target_disconnected();
  // The connection to the target failed before it came up.
  void on_connect_failed();

  // --- What the bridge feeds it ---
  // A notification of RX_CTL (4 bytes: length of the response) or of DATA (the response itself).
  void on_notify(uint16_t handle, const std::string &data);
  // The link is gone: clear the read state and fail every pending call.
  void on_disconnect();
  void check_timeouts(uint32_t now);
  // Polls RX_CTL on devices that do not notify (ShellyBluDevice::rpc_poll_response()).
  void poll_rx_ctl();
  // A new service discovery starts.
  void reset_service();

  // --- Public for the static NimBLE callbacks ---
  // Atomic, not volatile: the NimBLE task clears rx_accumulated_ and then drops this flag, and
  // loop() restarts a read as soon as it sees the flag down. Needs the ordering, not just visibility.
  std::atomic<bool> read_in_flight{false};
  uint32_t expected_response_len{0};
  std::string rx_accumulated;
  uint16_t svc_start{0};
  uint16_t svc_end{0};
  volatile bool tx_done{false};
  volatile bool poll_in_flight{false};
  uint8_t tx_ctl_retries{0};
  uint16_t diag_handle{0};
  uint8_t diag_step{0};
  const std::string &pending_tx_frame() const { return this->pending_tx_frame_; }
  RpcHost &host() { return this->host_; }
  void diag_next();
  void on_tx_ctl_failed(int status);
  void write_tx_ctl();

 protected:
  struct RpcJob {
    uint8_t mac[6];
    std::string method;
    std::string params;
    RpcCallback callback;
    bool has_result = false;
    bool result_ok = false;
    std::string result;
  };

  void send_frame_(const std::string &frame);
  std::string build_frame_(const std::string &method, const std::string &params);
  void dispatch_response_(const std::string &json);
  void start_next_job_();
  // Safe from any thread; the work is deferred. No-op when `seq` is not the running job.
  void finish_job_(uint32_t seq, bool ok, const std::string &result);
  void send_current_();
  // ESPHome thread: fails every pending call that was sent on an earlier connection.
  void fail_stale_();

  RpcHost &host_;
  ShellyBluBridge *bridge_;  // for the target device (it calls back into the bridge)

  uint32_t next_id_{1};
  // Counts connections that went down. on_disconnect() runs in the NimBLE task and only bumps this; the
  // pending list itself belongs to the ESPHome thread.
  std::atomic<uint32_t> link_gen_{0};
  std::vector<PendingRpc> pending_;
  std::string pending_tx_frame_;

  // The queue and the bookkeeping live on the ESPHome thread. cur_ is the running job and is the only part
  // the NimBLE task touches (result of the call), while the job is active. Callbacks to the user are always
  // deferred to the ESPHome thread.
  std::deque<RpcJob> queue_;
  RpcJob cur_;
  volatile bool job_active_{false};
  volatile bool timed_out_{false};
  volatile bool waiting_adv_{false};  // job started, target not heard yet
  static constexpr uint8_t SEEN_MAX = 8;
  uint8_t seen_[SEEN_MAX][6] = {};  // devices already reported while waiting
  uint8_t seen_count_{0};
  volatile uint32_t job_seq_{0};
  uint32_t job_started_ms_{0};
  uint32_t last_rx_poll_ms_{0};
  ShellyBluRpcTarget target_;
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
