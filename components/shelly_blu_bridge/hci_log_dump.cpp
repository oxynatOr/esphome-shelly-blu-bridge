#include "hci_log_dump.h"

#include "esphome/core/application.h"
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

// ESP-IDF 6 builds with picolibc, older versions with newlib: their funopen() write callbacks differ.
#ifdef __PICOLIBC__
ssize_t capture_write(void *cookie, const void *data, size_t len) {
#else
int capture_write(void *cookie, const char *data, int len) {
#endif
  static_cast<Capture *>(cookie)->text.append(static_cast<const char *>(data), static_cast<size_t>(len));
  return len;
}

constexpr size_t PART_LEN = 150;        // a log line must stay well under the logger's buffer
constexpr uint32_t LINE_PAUSE_MS = 25;  // the API log drops lines that come faster than it can send them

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
  uint32_t seq = 0;
  size_t pos = 0;
  while (pos < cap.text.size()) {
    size_t end = cap.text.find('\n', pos);
    if (end == std::string::npos)
      end = cap.text.size();
    // One record, in parts. Every line carries a number, so lines lost on the way (the API log drops lines when it is
    // sent too fast) show as a gap. The loop waits between the lines and keeps the watchdog fed.
    for (size_t part = pos; part < end; part += PART_LEN) {
      const size_t n = std::min(PART_LEN, end - part);
      const bool last = part + n >= end;
      ESP_LOGI(TAG, "s=%04x %.*s%s", (unsigned) (seq++ & 0xffff), (int) n, cap.text.c_str() + part, last ? "" : "\\");
      App.feed_wdt();
      delay(LINE_PAUSE_MS);
    }
    pos = end + 1;
  }
  ESP_LOGI(TAG, "---- HCI log end (%u lines) ----", (unsigned) seq);
}

#else

void dump_hci_log() {}

#endif

}  // namespace esphome::shelly_blu_bridge
