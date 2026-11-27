#include "mc_lock.h"

void mc_lock(mc_lock_t *lock)
{
    pthread_mutex_lock(lock);
}

void mc_unlock(mc_lock_t *lock)
{
    pthread_mutex_unlock(lock);
}

#include "mc_mutex.h"

void mc_mutex_init(mc_mutex_t *mutex)
{
    pthread_mutex_init(&mutex->m, NULL);
}

void mc_mutex_lock(mc_mutex_t *mutex)
{
    pthread_mutex_lock(&mutex->m);
}

void mc_mutex_unlock(mc_mutex_t *mutex)
{
    pthread_mutex_unlock(&mutex->m);
}
