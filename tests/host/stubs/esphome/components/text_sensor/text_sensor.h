// Host-test stub for the text sensor: remembers what was published.
#pragma once

#include <string>
#include <vector>

namespace esphome {
namespace text_sensor {

class TextSensor {
 public:
  void publish_state(const std::string &s) {
    this->state = s;
    this->history.push_back(s);
  }
  std::string state;
  std::vector<std::string> history;
};

}  // namespace text_sensor
}  // namespace esphome
