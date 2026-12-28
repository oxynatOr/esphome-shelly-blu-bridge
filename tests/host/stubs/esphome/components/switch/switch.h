// Host-test stub for the switch: remembers what was published.
#pragma once

#include <vector>

namespace esphome {
namespace switch_ {

class Switch {
 public:
  void publish_state(bool state) { this->history.push_back(state); }
  std::vector<bool> history;
};

}  // namespace switch_
}  // namespace esphome
