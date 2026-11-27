#include "mc_notify.h"
#include "mc_test.h"

static int s_calls;

static void listener(void *ctx)
{
    *(int *)ctx += 1;
}

void test_notify(void)
{
    mc_notify_clear();
    mc_notify_set_listener(listener, &s_calls);

    CHECK_EQ(mc_notify_post("Bad Id", "x"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_notify_post("test.n", NULL), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_notify_post("test.n", ""), MC_ERR_INVALID_ARG);
    CHECK_EQ(s_calls, 0);

    CHECK_EQ(mc_notify_post("test.n", "eins"), MC_OK);
    CHECK_EQ(mc_notify_post("test.m", "zwei"), MC_OK);
    CHECK_EQ(s_calls, 2);
    CHECK_EQ(mc_notify_count(), 2);
    CHECK_EQ(mc_notify_unread(), 2);

    mc_notification_t list[MC_NOTIFY_MAX];
    CHECK_EQ(mc_notify_list(list, MC_NOTIFY_MAX), 2);
    CHECK_STR(list[0].text, "zwei"); /* newest first */
    CHECK_STR(list[0].app_id, "test.m");
    CHECK_STR(list[1].text, "eins");
    CHECK(list[0].id > list[1].id);
    CHECK_EQ(mc_notify_list(list, 1), 1);

    mc_notify_mark_all_read();
    CHECK_EQ(mc_notify_unread(), 0);
    CHECK_EQ(s_calls, 3);

    /* overflow keeps the newest MC_NOTIFY_MAX */
    char text[16];
    for (int i = 0; i < MC_NOTIFY_MAX + 5; i++) {
        snprintf(text, sizeof(text), "n%d", i);
        CHECK_EQ(mc_notify_post("test.n", text), MC_OK);
    }
    CHECK_EQ(mc_notify_count(), MC_NOTIFY_MAX);
    CHECK_EQ(mc_notify_unread(), MC_NOTIFY_MAX);
    CHECK_EQ(mc_notify_list(list, MC_NOTIFY_MAX), MC_NOTIFY_MAX);
    snprintf(text, sizeof(text), "n%d", MC_NOTIFY_MAX + 4);
    CHECK_STR(list[0].text, text);
    CHECK_STR(list[MC_NOTIFY_MAX - 1].text, "n5");

    /* long texts are cut */
    char long_text[200];
    memset(long_text, 'x', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = '\0';
    CHECK_EQ(mc_notify_post("test.n", long_text), MC_OK);
    mc_notify_list(list, 1);
    CHECK_EQ(strlen(list[0].text), MC_NOTIFY_TEXT_MAX - 1);

    mc_notify_set_listener(NULL, NULL);
    mc_notify_clear();
    CHECK_EQ(mc_notify_count(), 0);
}
