#include "mc_lock.h"

void mc_lock(mc_lock_t *lock)
{
    portENTER_CRITICAL(lock);
}

void mc_unlock(mc_lock_t *lock)
{
    portEXIT_CRITICAL(lock);
}

#include "mc_mutex.h"

void mc_mutex_init(mc_mutex_t *mutex)
{
    mutex->handle = xSemaphoreCreateMutexStatic(&mutex->storage);
}

void mc_mutex_lock(mc_mutex_t *mutex)
{
    xSemaphoreTake(mutex->handle, portMAX_DELAY);
}

void mc_mutex_unlock(mc_mutex_t *mutex)
{
    xSemaphoreGive(mutex->handle);
}

#include "mc_sem.h"

#define SEM_MAX 64

void mc_sem_init(mc_sem_t *sem)
{
    sem->handle = xSemaphoreCreateCountingStatic(SEM_MAX, 0, &sem->storage);
}

void mc_sem_give(mc_sem_t *sem)
{
    xSemaphoreGive(sem->handle);
}

bool mc_sem_take(mc_sem_t *sem, uint32_t timeout_ms)
{
    TickType_t ticks = timeout_ms == MC_SEM_FOREVER ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(sem->handle, ticks) == pdTRUE;
}

void mc_sem_reset(mc_sem_t *sem)
{
    while (xSemaphoreTake(sem->handle, 0) == pdTRUE) {
    }
}
