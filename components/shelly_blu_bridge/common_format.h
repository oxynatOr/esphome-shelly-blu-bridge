#pragma once

#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <string>

namespace esphome {
namespace shelly_blu_bridge {

std::string str_sprintf(const char *fmt, ...);
std::string format_mac(const uint8_t *addr, bool little_endian = true);

// Lowercase hex of `len` bytes without separators ("4400e701"). Our own, because ESPHome's format_hex() is
// gone from current versions and its replacement writes into a caller-supplied buffer.
inline std::string hex_string(const uint8_t *data, size_t len) {
  static const char DIGITS[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; i++) {
    out += DIGITS[data[i] >> 4];
    out += DIGITS[data[i] & 0x0F];
  }
  return out;
}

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

}  // namespace shelly_blu_bridge
}  // namespace esphome
