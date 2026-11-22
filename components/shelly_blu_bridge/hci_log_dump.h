#pragma once

namespace esphome::shelly_blu_bridge {

// Debug aid: prints the HCI traffic ESP-IDF recorded (commands, events, ACL data both ways) to the log, as hex lines.
// It works only when the firmware is built with the ESP-IDF option CONFIG_BT_HCI_LOG_DEBUG_EN (see
// docs/debugging.md); without it this does nothing and costs nothing.
//
// Each log line is "hcilog: <part>". A record that does not fit one line is continued on the next line; the end of a
// record is a line with no trailing backslash.
void dump_hci_log();

}  // namespace esphome::shelly_blu_bridge
