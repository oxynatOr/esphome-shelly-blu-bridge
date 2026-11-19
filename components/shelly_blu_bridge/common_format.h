#pragma once

#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <string>

namespace esphome {
namespace shelly_blu_bridge {

std::string str_sprintf(const char *fmt, ...);
std::string format_mac(const uint8_t *addr, bool little_endian = true);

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
