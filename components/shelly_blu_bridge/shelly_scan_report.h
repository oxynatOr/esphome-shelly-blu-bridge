#pragma once

// The result of a "scan for Shelly devices" run: which Shelly devices were heard, with address, model and signal.
// Pure logic (no NimBLE, no ESPHome), so the host tests cover it.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace esphome::shelly_blu_bridge {

class ShellyScanReport {
 public:
  static constexpr size_t MAX_ENTRIES = 24;
  static constexpr size_t NAME_LEN = 31;
  static constexpr uint16_t FLAG_PAIRING_MODE = 0x0010;  // block 0x01 of the Allterco manufacturer data, bit 4

  struct Entry {
    uint8_t mac[6]{};
    int8_t rssi{-127};
    bool has_model{false};
    uint16_t model_id{0};
    bool has_flags{false};
    uint16_t flags{0};
    char name[NAME_LEN + 1]{};
  };

  // A Shelly device advertises its name as "ShellyXxx-<MAC>" (Gen2+) or "SBxx-<digits><letters>" (BLU).
  static bool is_shelly_name(const char *name, size_t len) {
    if (len >= 6 && std::memcmp(name, "Shelly", 6) == 0)
      return true;
    return len >= 5 && name[0] == 'S' && name[1] == 'B' && name[2] >= 'A' && name[2] <= 'Z' && name[3] >= 'A' &&
           name[3] <= 'Z' && name[4] == '-';
  }

  void start() {
    this->count_ = 0;
    this->overflow_ = 0;
    this->active_ = true;
  }
  void stop() { this->active_ = false; }
  bool active() const { return this->active_; }
  size_t count() const { return this->count_; }
  size_t overflow() const { return this->overflow_; }
  const Entry &entry(size_t i) const { return this->entries_[i]; }

  // One advertisement or scan response. `mfg` says the manufacturer data is Shelly's. Counts only if the
  // advertisement is from a Shelly device (manufacturer data or name). Returns true if it did.
  bool feed(const uint8_t mac[6], int rssi, bool mfg, bool has_model, uint16_t model_id, bool has_flags,
            uint16_t flags, const char *name, size_t name_len) {
    if (!this->active_)
      return false;
    const bool shelly = mfg || (name != nullptr && is_shelly_name(name, name_len));
    if (!shelly)
      return false;
    Entry *e = this->find_(mac);
    if (e == nullptr) {
      if (this->count_ >= MAX_ENTRIES) {
        this->overflow_++;
        return true;
      }
      e = &this->entries_[this->count_++];
      *e = Entry();  // the slot may still hold a device of an earlier scan: its name, model and flags
      std::memcpy(e->mac, mac, 6);
      e->rssi = static_cast<int8_t>(std::max(-127, std::min(0, rssi)));
    } else {
      e->rssi = std::max(e->rssi, static_cast<int8_t>(std::max(-127, std::min(0, rssi))));
    }
    // The model and the flags come with the manufacturer data, the name often in a different packet: keep what
    // each packet adds.
    if (has_model) {
      e->has_model = true;
      e->model_id = model_id;
    }
    if (has_flags) {
      e->has_flags = true;
      e->flags = flags;
    }
    if (name != nullptr && name_len > 0 && e->name[0] == '\0') {
      const size_t n = std::min(name_len, NAME_LEN);
      std::memcpy(e->name, name, n);
      e->name[n] = '\0';
    }
    return true;
  }

  // One line per device, strongest signal first: "AA:BB:CC:DD:EE:FF  <what>  -61 dBm  [pairing mode]  [configured]".
  // `model_name(id)` returns the model's name or nullptr; `configured(mac)` says the device is in the YAML.
  // At most `max_len` characters (0 = no limit): whole lines only, the rest is counted ("+N more").
  template<typename NameFn, typename ConfiguredFn>
  std::string format(NameFn model_name, ConfiguredFn configured, size_t max_len = 0) const {
    size_t order[MAX_ENTRIES];
    for (size_t i = 0; i < this->count_; i++)
      order[i] = i;
    std::sort(order, order + this->count_, [this](size_t a, size_t b) {
      return this->entries_[a].rssi > this->entries_[b].rssi;
    });
    std::string out;
    size_t shown = 0;
    for (size_t k = 0; k < this->count_; k++) {
      const Entry &e = this->entries_[order[k]];
      std::string line = this->line_(e, model_name, configured);
      const size_t room = max_len == 0 ? std::string::npos : max_len - 16;  // keep room for "+NN more"
      if (max_len != 0 && out.size() + line.size() + 1 > room && shown > 0)
        break;
      if (!out.empty())
        out += '\n';
      out += line;
      shown++;
    }
    const size_t hidden = this->count_ - shown + this->overflow_;
    if (hidden > 0) {
      char more[24];
      std::snprintf(more, sizeof(more), "%s+%u more", out.empty() ? "" : "\n", (unsigned) hidden);
      out += more;
    }
    return out;
  }

 protected:
  Entry *find_(const uint8_t mac[6]) {
    for (size_t i = 0; i < this->count_; i++) {
      if (std::memcmp(this->entries_[i].mac, mac, 6) == 0)
        return &this->entries_[i];
    }
    return nullptr;
  }

  template<typename NameFn, typename ConfiguredFn>
  std::string line_(const Entry &e, NameFn model_name, ConfiguredFn configured) const {
    char buf[160];
    int n = std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X  ", e.mac[0], e.mac[1], e.mac[2], e.mac[3],
                          e.mac[4], e.mac[5]);
    const char *known = e.has_model ? model_name(e.model_id) : nullptr;
    if (known != nullptr)
      n += std::snprintf(buf + n, sizeof(buf) - n, "%s", known);
    else if (e.name[0] != '\0')
      n += std::snprintf(buf + n, sizeof(buf) - n, "%s", e.name);
    else if (e.has_model)
      n += std::snprintf(buf + n, sizeof(buf) - n, "Shelly model 0x%04X", (unsigned) e.model_id);
    else
      n += std::snprintf(buf + n, sizeof(buf) - n, "Shelly device");
    n += std::snprintf(buf + n, sizeof(buf) - n, "  %d dBm", (int) e.rssi);
    if (e.has_flags && (e.flags & FLAG_PAIRING_MODE) != 0)
      n += std::snprintf(buf + n, sizeof(buf) - n, "  pairing mode");
    if (configured(e.mac))
      std::snprintf(buf + n, sizeof(buf) - n, "  configured");
    return buf;
  }

  Entry entries_[MAX_ENTRIES];
  size_t count_{0};
  size_t overflow_{0};
  bool active_{false};
};

}  // namespace esphome::shelly_blu_bridge
