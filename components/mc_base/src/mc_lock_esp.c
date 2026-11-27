#include "mc_lock.h"

void mc_lock(mc_lock_t *lock)
{
    portENTER_CRITICAL(lock);
}

void mc_unlock(mc_lock_t *lock)
{
    portEXIT_CRITICAL(lock);
}
