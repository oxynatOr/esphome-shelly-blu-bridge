#pragma once

// Decoding of base64url (RFC 4648 section 5), padded or not. No ESPHome, no mbedtls: the device-info
// payload of a Shelly is the only user, and a host test covers it.

#include <cstdint>
#include <string>

namespace esphome {
namespace shelly_blu_bridge {

// Returns false on a character outside the alphabet or an impossible length. Padding, when present, must be
// correct; a trailing "=" is accepted but not required.
inline bool base64url_decode(const std::string &input, std::string &output) {
  output.clear();
  size_t n = input.size();
  while (n > 0 && input[n - 1] == '=')
    n--;
  if (n % 4 == 1)
    return false;
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < n; i++) {
    const char c = input[i];
    int v;
    if (c >= 'A' && c <= 'Z')
      v = c - 'A';
    else if (c >= 'a' && c <= 'z')
      v = c - 'a' + 26;
    else if (c >= '0' && c <= '9')
      v = c - '0' + 52;
    else if (c == '-' || c == '+')
      v = 62;
    else if (c == '_' || c == '/')
      v = 63;
    else
      return false;
    acc = (acc << 6) | (uint32_t) v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      output += (char) ((acc >> bits) & 0xFF);
    }
  }
  return true;
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
