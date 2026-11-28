/*
 * Task book (L3): the only place that creates tasks. Every task is booked
 * with its owner (app id, or "os"), so stopping an app and assigning a crash
 * to an app can find its tasks.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_TASKS_MAX 24
#define MC_TASK_NAME_MAX 16 /* incl. NUL, like configMAX_TASK_NAME_LEN */

typedef void (*mc_task_fn_t)(void *arg);

typedef struct {
    const char *owner;     /**< app id or "os" */
    const char *name;      /**< short task name, truncated to 15 characters */
    mc_task_fn_t fn;       /**< task body; the task ends when it returns */
    void *arg;
    uint32_t stack_bytes;
    int priority;
} mc_task_params_t;

/** Starts a booked task. MC_ERR_FULL if the book has no free slot. */
mc_err_t mc_tasks_start(const mc_task_params_t *params);

/** Number of booked tasks of @p owner, or of all tasks if @p owner is NULL. */
size_t mc_tasks_count(const char *owner);

/** Copies the owner of the calling task into @p out. False if it is not booked. */
bool mc_tasks_current_owner(char *out, size_t len);

/** Lets the calling task sleep. */
void mc_tasks_sleep_ms(uint32_t ms);

/** Waits until no booked task is left. False on timeout. */
bool mc_tasks_wait_idle(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
