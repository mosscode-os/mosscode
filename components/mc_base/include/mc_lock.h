/*
 * Short critical sections for OS code (never held across blocking calls,
 * logging or allocation). Device: spinlock, host: pthread mutex.
 */
#pragma once

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
typedef portMUX_TYPE mc_lock_t;
#define MC_LOCK_INIT portMUX_INITIALIZER_UNLOCKED
#else
#include <pthread.h>
typedef pthread_mutex_t mc_lock_t;
#define MC_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
#endif

#ifdef __cplusplus
extern "C" {
#endif

void mc_lock(mc_lock_t *lock);
void mc_unlock(mc_lock_t *lock);

#ifdef __cplusplus
}
#endif
