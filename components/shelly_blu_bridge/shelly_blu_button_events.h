#pragma once

// The button events of the multi-button models (RC Button 4, Wall Switch 4, Remote Control ZB). Each
// model lists the events it can send in the order of its callback table; the slot is the index into
// that table, the name goes into the log. One lookup instead of a pair of switches per model.

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace shelly_blu_bridge {

struct ButtonEventSlot {
  uint8_t code;
  const char *name;
};

// Index of `code` in the model's table, or -1 when the model has no such event.
template<size_t N> inline int button_event_slot(const ButtonEventSlot (&slots)[N], uint8_t code) {
  for (size_t i = 0; i < N; i++) {
    if (slots[i].code == code)
      return (int) i;
  }
  return -1;
}

template<size_t N> inline const char *button_event_name(const ButtonEventSlot (&slots)[N], uint8_t code) {
  const int slot = button_event_slot(slots, code);
  return slot < 0 ? "unknown" : slots[slot].name;
}

}  // namespace shelly_blu_bridge
}  // namespace esphome
