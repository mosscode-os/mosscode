#pragma once

#include "mc_tasks.h"

/* Starts a thread that runs fn(arg). */
mc_err_t mc_tasks_port_spawn(const char *name, void (*fn)(void *), void *arg, uint32_t stack_bytes, int priority);
/* Handle of the calling thread. */
void *mc_tasks_port_self(void);
/* Ends the calling thread; called as the last step of a booked task. */
void mc_tasks_port_exit(void);
void mc_tasks_port_sleep_ms(uint32_t ms);
