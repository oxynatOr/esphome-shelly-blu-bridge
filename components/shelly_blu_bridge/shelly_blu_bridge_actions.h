#pragma once

// Automation actions of the bridge: shelly_blu_bridge.rpc_call and shelly_blu_bridge.wifi_setup,
// with the two small helpers they need.

#include "shelly_blu_bridge.h"

namespace esphome {
namespace shelly_blu_bridge {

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
