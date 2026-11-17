#include "common_format.h"

#include <cstdarg>
#include <cstdio>

namespace esphome {
namespace shelly_blu_bridge {

std::string str_sprintf(const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  va_list args_copy;
  va_copy(args_copy, args);
  // Measure first: a fixed buffer used to cut long results (an RPC frame with sizeable params)
  // off silently, which left invalid JSON behind.
  const int len = vsnprintf(nullptr, 0, fmt, args);
  va_end(args);
  std::string out;
  if (len > 0) {
    out.resize((size_t) len);
    vsnprintf(&out[0], (size_t) len + 1, fmt, args_copy);
  }
  va_end(args_copy);
  return out;
}

std::string format_mac(const uint8_t *addr, bool little_endian) {
  if (addr == nullptr) {
    return "00:00:00:00:00:00";
  }

  if (little_endian) {
    return str_sprintf("%02X:%02X:%02X:%02X:%02X:%02X",
                       addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
  }

  return str_sprintf("%02X:%02X:%02X:%02X:%02X:%02X",
                     addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
