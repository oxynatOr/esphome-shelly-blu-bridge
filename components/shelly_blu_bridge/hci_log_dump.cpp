#include "hci_log_dump.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include "sdkconfig.h"
#endif

#ifdef CONFIG_BT_HCI_LOG_DEBUG_EN
#include <algorithm>
#include <cstdio>
#include <string>

// ESP-IDF's own functions (components/bt/common/hci_log); declared here so no private include path is needed.
extern "C" void bt_hci_log_hci_data_show(void);
#endif

namespace esphome::shelly_blu_bridge {

static const char *const TAG = "hcilog";

#ifdef CONFIG_BT_HCI_LOG_DEBUG_EN

namespace {

// bt_hci_log_hci_data_show() prints with printf. stdout is pointed at a buffer for the call, so the text can be sent
// through the normal log (and reach the API log, not only the serial console).
struct Capture {
  std::string text;
};

int capture_write(void *cookie, const char *data, int len) {
  static_cast<Capture *>(cookie)->text.append(data, static_cast<size_t>(len));
  return len;
}

constexpr size_t PART_LEN = 150;  // a log line must stay well under the logger's buffer

}  // namespace

void dump_hci_log() {
  Capture cap;
  FILE *capture = funopen(&cap, nullptr, capture_write, nullptr, nullptr);
  if (capture == nullptr) {
    ESP_LOGW(TAG, "cannot capture the HCI log (funopen failed)");
    return;
  }
  FILE *const saved = stdout;
  stdout = capture;
  bt_hci_log_hci_data_show();
  fflush(capture);
  stdout = saved;
  fclose(capture);

  ESP_LOGI(TAG, "---- HCI log begin (%u bytes) ----", (unsigned) cap.text.size());
  size_t pos = 0;
  while (pos < cap.text.size()) {
    size_t end = cap.text.find('\n', pos);
    const bool has_end = end != std::string::npos;
    if (!has_end)
      end = cap.text.size();
    // One record, in parts. The log is sent while the main loop waits, a little at a time, or lines get lost.
    for (size_t part = pos; part < end; part += PART_LEN) {
      const size_t n = std::min(PART_LEN, end - part);
      const bool last = part + n >= end;
      ESP_LOGI(TAG, "%.*s%s", (int) n, cap.text.c_str() + part, last ? "" : "\\");
      delay(8);
    }
    pos = end + 1;
  }
  ESP_LOGI(TAG, "---- HCI log end ----");
}

#else

void dump_hci_log() {}

#endif

}  // namespace esphome::shelly_blu_bridge
