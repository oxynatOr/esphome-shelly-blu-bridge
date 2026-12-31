#pragma once

// The JSON frame of one mOS RPC call. Pure text, so a host test can check it, including the long params that
// once got cut off at 255 characters.

#include "common_format.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace esphome {
namespace shelly_blu_bridge {

inline std::string rpc_build_frame(uint32_t id, const std::string &method, const std::string &params) {
  if (params.empty())
    return str_sprintf("{\"id\":%u,\"method\":\"%s\",\"src\":\"shelly-app\"}", (unsigned) id, method.c_str());
  return str_sprintf("{\"id\":%u,\"method\":\"%s\",\"params\":%s,\"src\":\"shelly-app\"}", (unsigned) id,
                     method.c_str(), params.c_str());
}

// The error code of a call the device refused inside a normal answer, 0 if it did not. The BLU TRV answers
// {"id":35,...,"result":{"code":-102,"message":"Error"}} instead of a top-level "error". Only a negative "code" as the
// first key of the result counts, so a result that has a "code" of its own further in is not taken for a refusal.
inline int rpc_refused_code(const std::string &json) {
  static const std::string KEY = "\"result\":{\"code\":";
  const size_t pos = json.find(KEY);
  if (pos == std::string::npos)
    return 0;
  const int code = atoi(json.c_str() + pos + KEY.size());
  return code < 0 ? code : 0;
}

// Whether the answer to a call means success. A failure carries a top-level "error" instead of "result", or a refusal
// inside the result. A key called "error" inside a result must not turn a success into a failure, so only an "error"
// ahead of any "result" counts.
inline bool rpc_response_ok(const std::string &json) {
  const size_t error_pos = json.find("\"error\"");
  const size_t result_pos = json.find("\"result\"");
  if (error_pos != std::string::npos && (result_pos == std::string::npos || error_pos < result_pos))
    return false;
  return rpc_refused_code(json) == 0;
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
