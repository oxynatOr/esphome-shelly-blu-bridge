#pragma once

// The JSON frame of one mOS RPC call. Pure text, so a host test can check it, including the long params that
// once got cut off at 255 characters.

#include "common_format.h"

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

}  // namespace shelly_blu_bridge
}  // namespace esphome
