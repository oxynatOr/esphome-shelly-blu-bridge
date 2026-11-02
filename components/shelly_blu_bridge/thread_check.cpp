#include "thread_check.h"

#ifdef SHELLY_BLU_THREAD_CHECKS

#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

namespace esphome {
namespace shelly_blu_bridge {

static const char *const TAG = "shelly_blu_thr";

static constexpr uint32_t REPORT_INTERVAL_MS = 60000;
static constexpr size_t MAX_PLACES = 24;
static constexpr size_t BUCKETS = 7;
// Upper edges of the wait buckets in microseconds; the last bucket is everything above.
static constexpr uint32_t BUCKET_EDGE_US[BUCKETS - 1] = {1000, 2000, 4000, 8000, 16000, 32000};

struct Place {
  const char *where;
  uint32_t count;
};

static TaskHandle_t g_main_task = nullptr;
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
static Place g_places[MAX_PLACES];
static size_t g_place_count = 0;
static uint32_t g_other_places = 0;  // calls from places beyond MAX_PLACES
static uint32_t g_buckets[BUCKETS];
static uint32_t g_wait_max_us = 0;
static uint32_t g_last_report_ms = 0;

void thread_check_init() {
  g_main_task = xTaskGetCurrentTaskHandle();
  g_last_report_ms = millis();
  ESP_LOGI(TAG, "thread checks on: counting calls outside the main task, summary every %us",
           (unsigned) (REPORT_INTERVAL_MS / 1000));
}

void thread_check_hit(const char *where) {
  if (xTaskGetCurrentTaskHandle() == g_main_task)
    return;
  portENTER_CRITICAL(&g_mux);
  size_t i = 0;
  for (; i < g_place_count; i++) {
    if (std::strcmp(g_places[i].where, where) == 0)
      break;
  }
  if (i < g_place_count) {
    g_places[i].count++;
  } else if (g_place_count < MAX_PLACES) {
    g_places[g_place_count].where = where;
    g_places[g_place_count].count = 1;
    g_place_count++;
  } else {
    g_other_places++;
  }
  portEXIT_CRITICAL(&g_mux);
}

void thread_check_latency(uint32_t wait_us) {
  size_t b = 0;
  while (b < BUCKETS - 1 && wait_us >= BUCKET_EDGE_US[b])
    b++;
  portENTER_CRITICAL(&g_mux);
  g_buckets[b]++;
  if (wait_us > g_wait_max_us)
    g_wait_max_us = wait_us;
  portEXIT_CRITICAL(&g_mux);
}

// Only the main task touches these, so no lock.
static constexpr uint32_t SLOW_US = 8000;  // a gap or a run above this is counted as slow
static uint32_t g_last_enter_us = 0;
static uint32_t g_loops = 0;
static uint32_t g_gap_max_us = 0;
static uint32_t g_gap_slow = 0;
static uint32_t g_run_max_us = 0;
static uint32_t g_run_slow = 0;

static constexpr size_t SECTIONS = 6;
static uint32_t g_mark_us[SECTIONS];

void thread_check_mark(uint8_t section) {
  if (section < SECTIONS)
    g_mark_us[section] = (uint32_t) esp_timer_get_time();
}

ThreadCheckLoopScope::ThreadCheckLoopScope() : start_us_((uint32_t) esp_timer_get_time()) {
  if (g_last_enter_us != 0) {
    const uint32_t gap = this->start_us_ - g_last_enter_us;
    if (gap > g_gap_max_us)
      g_gap_max_us = gap;
    if (gap > SLOW_US)
      g_gap_slow++;
  }
  g_last_enter_us = this->start_us_;
  g_loops++;
  std::memset(g_mark_us, 0, sizeof(g_mark_us));
}

ThreadCheckLoopScope::~ThreadCheckLoopScope() {
  const uint32_t run = (uint32_t) esp_timer_get_time() - this->start_us_;
  if (run > g_run_max_us)
    g_run_max_us = run;
  if (run > SLOW_US) {
    g_run_slow++;
    // Time spent up to each mark; a section that was never reached shows 0.
    uint32_t t[SECTIONS];
    uint32_t prev = this->start_us_;
    for (size_t i = 0; i < SECTIONS; i++) {
      t[i] = g_mark_us[i] != 0 ? g_mark_us[i] - prev : 0;
      if (g_mark_us[i] != 0)
        prev = g_mark_us[i];
    }
    ESP_LOGI(TAG, "slow loop() %u us: adv %u, pairing %u, notify %u, rpc %u, idle/error %u, rest %u",
             (unsigned) run, (unsigned) t[0], (unsigned) t[1], (unsigned) t[2], (unsigned) t[3], (unsigned) t[4],
             (unsigned) (run - (prev - this->start_us_)));
  }
}

void thread_check_tick() {
  const uint32_t now = millis();
  if (now - g_last_report_ms < REPORT_INTERVAL_MS)
    return;
  g_last_report_ms = now;
  ESP_LOGI(TAG, "thread-check bridge loop(): %u calls, gap between calls max %u us (%u over %u us), own run max %u us "
                "(%u over %u us)",
           (unsigned) g_loops, (unsigned) g_gap_max_us, (unsigned) g_gap_slow, (unsigned) SLOW_US,
           (unsigned) g_run_max_us, (unsigned) g_run_slow, (unsigned) SLOW_US);
  g_loops = g_gap_max_us = g_gap_slow = g_run_max_us = g_run_slow = 0;

  // Copy under the lock, log outside it, then start over.
  Place places[MAX_PLACES];
  size_t place_count;
  uint32_t other;
  uint32_t buckets[BUCKETS];
  uint32_t wait_max;
  portENTER_CRITICAL(&g_mux);
  place_count = g_place_count;
  std::memcpy(places, g_places, sizeof(places));
  other = g_other_places;
  std::memcpy(buckets, g_buckets, sizeof(buckets));
  wait_max = g_wait_max_us;
  g_place_count = 0;
  g_other_places = 0;
  std::memset(g_buckets, 0, sizeof(g_buckets));
  g_wait_max_us = 0;
  portEXIT_CRITICAL(&g_mux);

  uint32_t total = other;
  for (size_t i = 0; i < place_count; i++)
    total += places[i].count;
  ESP_LOGI(TAG, "thread-check last %us: %u call(s) outside the main task", (unsigned) (REPORT_INTERVAL_MS / 1000),
           (unsigned) total);
  for (size_t i = 0; i < place_count; i++)
    ESP_LOGI(TAG, "thread-check   %5u x %s", (unsigned) places[i].count, places[i].where);
  if (other != 0)
    ESP_LOGI(TAG, "thread-check   %5u x (further places, table full)", (unsigned) other);

  uint32_t entries = 0;
  for (size_t b = 0; b < BUCKETS; b++)
    entries += buckets[b];
  ESP_LOGI(TAG,
           "thread-check queue wait, %u entries: <1ms %u, <2ms %u, <4ms %u, <8ms %u, <16ms %u, <32ms %u, more %u, "
           "max %u us",
           (unsigned) entries, (unsigned) buckets[0], (unsigned) buckets[1], (unsigned) buckets[2],
           (unsigned) buckets[3], (unsigned) buckets[4], (unsigned) buckets[5], (unsigned) buckets[6],
           (unsigned) wait_max);
}

}  // namespace shelly_blu_bridge
}  // namespace esphome

#endif  // SHELLY_BLU_THREAD_CHECKS
