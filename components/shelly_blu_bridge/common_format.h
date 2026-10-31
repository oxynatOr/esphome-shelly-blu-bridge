#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace esphome {
namespace shelly_blu_bridge {

std::string str_sprintf(const char *fmt, ...);
std::string format_mac(const uint8_t *addr, bool little_endian = true);

}  // namespace shelly_blu_bridge
}  // namespace esphome
