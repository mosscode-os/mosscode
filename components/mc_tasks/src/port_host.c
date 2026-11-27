#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "mc_tasks_port.h"

typedef struct {
    void (*fn)(void *);
    void *arg;
} start_t;

static void *thread_main(void *p)
{
    start_t s = *(start_t *)p;
    free(p);
    s.fn(s.arg);
    return NULL;
}

mc_err_t mc_tasks_port_spawn(const char *name, void (*fn)(void *), void *arg, uint32_t stack_bytes, int priority)
{
    (void)name;
    (void)stack_bytes; /* host threads use the default stack */
    (void)priority;

    start_t *s = malloc(sizeof(*s));
    if (!s) {
        return MC_ERR_NO_MEM;
    }
    s->fn = fn;
    s->arg = arg;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    int rc = pthread_create(&t, &attr, thread_main, s);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(s);
        return MC_ERR_NO_MEM;
    }
    return MC_OK;
}

void *mc_tasks_port_self(void)
{
    return (void *)(uintptr_t)pthread_self();
}

void mc_tasks_port_exit(void)
{
    /* The host thread ends when thread_main returns. */
}

void mc_tasks_port_sleep_ms(uint32_t ms)
{
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}
