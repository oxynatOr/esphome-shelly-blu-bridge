#pragma once

// Automation actions of the bridge: shelly_blu_bridge.rpc_call and shelly_blu_bridge.wifi_setup,
// with the two small helpers they need.

#include "common_format.h"
#include "shelly_blu_bridge.h"

namespace esphome {
namespace shelly_blu_bridge {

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

// shelly_blu_bridge.scan: listens for Shelly devices for a while and hands over the list, one device per line:
// "AA:BB:CC:DD:EE:FF  Shelly BLU Door/Window  -61 dBm  pairing mode  configured". The address is the one to give
// rpc_call or wifi_setup.
template<typename... Ts> class ScanAction : public Action<Ts...>, public Parented<ShellyBluBridge> {
 public:
  TEMPLATABLE_VALUE(uint32_t, duration)

  void set_complete_trigger(Trigger<std::string> *t) { this->complete_ = t; }

  void play(const Ts &...x) override {
    Trigger<std::string> *t = this->complete_;
    this->parent_->scan_for_devices(this->duration_.value(x...), [t](const std::string &report) {
      if (t != nullptr)
        t->trigger(report);
    });
  }

 protected:
  Trigger<std::string> *complete_{nullptr};
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
