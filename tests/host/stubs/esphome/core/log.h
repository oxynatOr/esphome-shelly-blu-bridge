// Host-test stub for esphome/core/log.h.
//
// bthome_parser.h is deliberately free of ESPHome dependencies apart from the log
// macros, so stubbing them is enough to compile and run the parser on a PC.
// Define BTHOME_TEST_VERBOSE_LOG to see what the parser logs.
#pragma once

#include <cstdio>

#ifdef BTHOME_TEST_VERBOSE_LOG
#define BTHOME_TEST_LOG_(level, tag, ...)  \
  do {                                     \
    std::printf("[%s][%s] ", level, tag);  \
    std::printf(__VA_ARGS__);              \
    std::printf("\n");                     \
  } while (0)
#else
#define BTHOME_TEST_LOG_(level, tag, ...) ((void) 0)
#endif

#define ESP_LOGV(tag, ...) BTHOME_TEST_LOG_("V", tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) BTHOME_TEST_LOG_("D", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) BTHOME_TEST_LOG_("I", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) BTHOME_TEST_LOG_("W", tag, __VA_ARGS__)
#define ESP_LOGE(tag, ...) BTHOME_TEST_LOG_("E", tag, __VA_ARGS__)
