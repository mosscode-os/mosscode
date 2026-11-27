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
