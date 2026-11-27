/*
 * Logging macros. On the device they map to ESP_LOGx, on the host to stderr.
 */
#pragma once

#ifdef ESP_PLATFORM
#include "esp_log.h"
#define MC_LOGE(tag, fmt, ...) ESP_LOGE(tag, fmt, ##__VA_ARGS__)
#define MC_LOGW(tag, fmt, ...) ESP_LOGW(tag, fmt, ##__VA_ARGS__)
#define MC_LOGI(tag, fmt, ...) ESP_LOGI(tag, fmt, ##__VA_ARGS__)
#define MC_LOGD(tag, fmt, ...) ESP_LOGD(tag, fmt, ##__VA_ARGS__)
#else
#include <stdio.h>
#define MC_LOG_HOST_(lvl, tag, fmt, ...) fprintf(stderr, lvl " (%s) " fmt "\n", tag, ##__VA_ARGS__)
#define MC_LOGE(tag, fmt, ...) MC_LOG_HOST_("E", tag, fmt, ##__VA_ARGS__)
#define MC_LOGW(tag, fmt, ...) MC_LOG_HOST_("W", tag, fmt, ##__VA_ARGS__)
#define MC_LOGI(tag, fmt, ...) MC_LOG_HOST_("I", tag, fmt, ##__VA_ARGS__)
#define MC_LOGD(tag, fmt, ...) ((void)0)
#endif
