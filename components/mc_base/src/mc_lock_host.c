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

#include <errno.h>
#include <time.h>

#include "mc_sem.h"

void mc_sem_init(mc_sem_t *sem)
{
    pthread_mutex_init(&sem->m, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&sem->c, &attr);
    pthread_condattr_destroy(&attr);
    sem->count = 0;
}

void mc_sem_give(mc_sem_t *sem)
{
    pthread_mutex_lock(&sem->m);
    sem->count++;
    pthread_cond_signal(&sem->c);
    pthread_mutex_unlock(&sem->m);
}

bool mc_sem_take(mc_sem_t *sem, uint32_t timeout_ms)
{
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&sem->m);
    int rc = 0;
    while (sem->count == 0 && rc != ETIMEDOUT) {
        rc = timeout_ms == MC_SEM_FOREVER ? pthread_cond_wait(&sem->c, &sem->m)
                                          : pthread_cond_timedwait(&sem->c, &sem->m, &deadline);
    }
    bool ok = sem->count > 0;
    if (ok) {
        sem->count--;
    }
    pthread_mutex_unlock(&sem->m);
    return ok;
}

void mc_sem_reset(mc_sem_t *sem)
{
    pthread_mutex_lock(&sem->m);
    sem->count = 0;
    pthread_mutex_unlock(&sem->m);
}
