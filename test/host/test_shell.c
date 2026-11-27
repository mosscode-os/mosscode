#include <stdatomic.h>
#include <time.h>

#include "mc_display.h"
#include "mc_notify.h"
#include "mc_shell.h"
#include "mc_tasks.h"
#include "mc_test.h"

static atomic_int s_release;
static atomic_int s_ran;

static mc_err_t waiting_main(mc_app_t *app)
{
    (void)app;
    atomic_fetch_add(&s_ran, 1);
    while (!atomic_load(&s_release)) {
    }
    return MC_OK;
}

static const mc_app_manifest_t s_manifest = {
    .id = "test.shell", .name = "Shell-Test", .version = "1.0.0", .stack_kib = 4,
};

static void sleep_ms(int ms)
{
    struct timespec ts = {.tv_sec = 0, .tv_nsec = ms * 1000000L};
    nanosleep(&ts, NULL);
}

/* Runs after the gate is sealed and the display is up. */
void test_shell(void)
{
    mc_shell_app_t app = {.manifest = &s_manifest, .main = waiting_main};
    CHECK_EQ(mc_shell_register(NULL), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_EQ(mc_shell_register(&app), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_shell_app_count(), 1);

    CHECK_EQ(mc_shell_launch("test.unknown"), MC_ERR_NOT_FOUND);
    CHECK(!mc_shell_running("test.shell"));
    CHECK_EQ(mc_shell_launch("test.shell"), MC_OK);
    CHECK(mc_shell_running("test.shell"));
    CHECK_EQ(mc_shell_launch("test.shell"), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_tasks_count("test.shell"), 1);

    atomic_store(&s_release, 1);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK(!mc_shell_running("test.shell"));
    CHECK_EQ(atomic_load(&s_ran), 1);

    /* can run again after it ended */
    CHECK_EQ(mc_shell_launch("test.shell"), MC_OK);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK_EQ(atomic_load(&s_ran), 2);

    /* home screen, then a notification shows up after the UI timer ran */
    CHECK_EQ(mc_shell_ui_start(), MC_OK);
    CHECK_EQ(mc_shell_ui_start(), MC_ERR_INVALID_STATE);
    mc_display_ui_render_now();

    mc_display_stats_t before, after;
    mc_display_get_stats(&before);
    CHECK_EQ(mc_notify_post("test.shell", "Neue Nachricht"), MC_OK);
    sleep_ms(300);
    mc_display_ui_step();
    mc_display_ui_render_now();
    mc_display_get_stats(&after);
    CHECK(after.fast + after.gray + after.full > before.fast + before.gray + before.full);
    mc_notify_clear();
}
