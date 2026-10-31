#include "common_format.h"

#include <cstdarg>
#include <cstdio>

namespace esphome {
namespace shelly_blu_bridge {

std::string str_sprintf(const char *fmt, ...) {
  char buf[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  return std::string(buf);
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
