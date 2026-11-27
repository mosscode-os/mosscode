/*
 * Mutex for longer critical sections that may block (e.g. the UI lock).
 * Call mc_mutex_init() once before use.
 */
#pragma once

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
typedef struct {
    StaticSemaphore_t storage;
    SemaphoreHandle_t handle;
} mc_mutex_t;
#else
#include <pthread.h>
typedef struct {
    pthread_mutex_t m;
} mc_mutex_t;
#endif

#ifdef __cplusplus
extern "C" {
#endif

void mc_mutex_init(mc_mutex_t *mutex);
void mc_mutex_lock(mc_mutex_t *mutex);
void mc_mutex_unlock(mc_mutex_t *mutex);

#ifdef __cplusplus
}
#endif
