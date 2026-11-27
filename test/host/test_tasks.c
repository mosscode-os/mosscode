#include <stdatomic.h>

#include "mc_tasks.h"
#include "mc_test.h"

static atomic_int s_release;
static atomic_int s_seen_owner_ok;

static void worker(void *arg)
{
    char owner[MC_APP_ID_MAX];
    if (mc_tasks_current_owner(owner, sizeof(owner)) && strcmp(owner, (const char *)arg) == 0) {
        atomic_store(&s_seen_owner_ok, 1);
    }
    while (!atomic_load(&s_release)) {
        /* wait until the test has looked at the book */
    }
}

void test_tasks(void)
{
    char owner[MC_APP_ID_MAX];
    CHECK(!mc_tasks_current_owner(owner, sizeof(owner))); /* main thread is not booked */

    mc_task_params_t p = {.owner = "test.tasks", .name = "worker", .fn = worker, .arg = "test.tasks",
                          .stack_bytes = 4096, .priority = 1};
    CHECK_EQ(mc_tasks_start(&p), MC_OK);
    CHECK_EQ(mc_tasks_count("test.tasks"), 1);
    CHECK_EQ(mc_tasks_count("other"), 0);
    CHECK_EQ(mc_tasks_count(NULL), 1);

    atomic_store(&s_release, 1);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK_EQ(mc_tasks_count(NULL), 0);
    CHECK_EQ(atomic_load(&s_seen_owner_ok), 1);

    mc_task_params_t bad = p;
    bad.owner = "No Owner";
    CHECK_EQ(mc_tasks_start(&bad), MC_ERR_INVALID_ARG);
    bad = p;
    bad.fn = NULL;
    CHECK_EQ(mc_tasks_start(&bad), MC_ERR_INVALID_ARG);
}
