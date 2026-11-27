/*
 * Counting semaphore, e.g. to wait for events. Call mc_sem_init() once.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MC_SEM_FOREVER UINT32_MAX

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
typedef struct {
    StaticSemaphore_t storage;
    SemaphoreHandle_t handle;
} mc_sem_t;
#else
#include <pthread.h>
typedef struct {
    pthread_mutex_t m;
    pthread_cond_t c;
    uint32_t count;
} mc_sem_t;
#endif

#ifdef __cplusplus
extern "C" {
#endif

void mc_sem_init(mc_sem_t *sem);
void mc_sem_give(mc_sem_t *sem);
/** Waits up to @p timeout_ms (MC_SEM_FOREVER: no limit). False on timeout. */
bool mc_sem_take(mc_sem_t *sem, uint32_t timeout_ms);
/** Sets the count back to 0. */
void mc_sem_reset(mc_sem_t *sem);

#ifdef __cplusplus
}
#endif
