// Host-test stub for esphome/core/hal.h: a clock the test moves by hand.
#pragma once

#include <cstdint>

namespace esphome {

inline uint32_t &host_test_clock() {
  static uint32_t now = 0;
  return now;
}

inline uint32_t millis() { return host_test_clock(); }

}  // namespace esphome
