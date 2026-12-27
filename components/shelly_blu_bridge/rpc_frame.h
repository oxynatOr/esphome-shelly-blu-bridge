#pragma once

// The JSON frame of one mOS RPC call. Pure text, so a host test can check it, including the long params that
// once got cut off at 255 characters.

#include "common_format.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace esphome {
namespace shelly_blu_bridge {

inline std::string rpc_build_frame(uint32_t id, const std::string &method, const std::string &params) {
  if (params.empty())
    return str_sprintf("{\"id\":%u,\"method\":\"%s\",\"src\":\"shelly-app\"}", (unsigned) id, method.c_str());
  return str_sprintf("{\"id\":%u,\"method\":\"%s\",\"params\":%s,\"src\":\"shelly-app\"}", (unsigned) id,
                     method.c_str(), params.c_str());
}

// What the log may show of an RPC frame, cut to `max` characters. A device's config carries its location
// (coordinates), so such a frame is not shown at all. Every log line with RPC content goes through here.
inline std::string rpc_log_text(const std::string &frame, size_t max) {
  if (frame.find("\"location\"") != std::string::npos)
    return "(not shown, contains the location)";
  return frame.size() > max ? frame.substr(0, max) + "..." : frame;
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
