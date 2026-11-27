#include "mc_lock.h"

void mc_lock(mc_lock_t *lock)
{
    pthread_mutex_lock(lock);
}

void mc_unlock(mc_lock_t *lock)
{
    pthread_mutex_unlock(lock);
}
