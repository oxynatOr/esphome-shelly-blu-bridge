// Host-test stub for the clock.
#pragma once

#include <cstdint>

namespace esphome {
namespace time {

struct ESPTime {
  uint32_t timestamp;
};

class RealTimeClock {
 public:
  ESPTime now() { return ESPTime{1700000000}; }
};

}  // namespace time
}  // namespace esphome
