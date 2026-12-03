#include <stdint.h>

#include "app_hello.h"
#include "mc_fs.h"
#include "mc_gate_os.h"
#include "mc_settings.h"
#include "mc_shell.h"
#include "mc_test.h"

static char s_last_app[MC_APP_ID_MAX];
static char s_last_text[128];
static int s_notify_calls;

static mc_err_t fake_notify(const char *app_id, const char *text)
{
    snprintf(s_last_app, sizeof(s_last_app), "%s", app_id);
    snprintf(s_last_text, sizeof(s_last_text), "%s", text);
    s_notify_calls++;
    return MC_OK;
}

static mc_err_t app_read(const char *app_id, mc_fs_area_t area, const char *name, uint32_t offset, void *buf,
                         size_t size, size_t *got)
{
    return mc_fs_app_read(app_id, (int)area, name, offset, buf, size, got);
}

static mc_err_t app_size(const char *app_id, mc_fs_area_t area, const char *name, uint32_t *size)
{
    return mc_fs_app_size(app_id, (int)area, name, size);
}

static mc_err_t writer_open(const char *app_id, const char *name, uint64_t quota, void **writer)
{
    return mc_fs_app_writer_open(app_id, name, quota, (mc_fs_writer_t **)writer);
}

static mc_err_t writer_append(void *writer, const void *data, size_t len)
{
    return mc_fs_writer_append((mc_fs_writer_t *)writer, data, len);
}

static mc_err_t writer_close(void *writer, bool commit)
{
    if (commit) {
        return mc_fs_writer_commit((mc_fs_writer_t *)writer);
    }
    mc_fs_writer_abort((mc_fs_writer_t *)writer);
    return MC_OK;
}

/* time_now_ms is left NULL on purpose: the op is "not supported".
 * The UI ops of the shell are added in test_gate(). */
static mc_gate_ops_t s_ops = {
    .kv_get = mc_settings_get,
    .kv_set = mc_settings_set,
    .notify_post = fake_notify,
    .fs_read = app_read,
    .fs_size = app_size,
    .fs_writer_open = writer_open,
    .fs_writer_append = writer_append,
    .fs_writer_close = writer_close,
};

static const mc_app_manifest_t s_quiet = {
    .id = "test.quiet", .name = "Quiet", .version = "1.0.0", .caps = 0, .psram_kib = 1,
};

static const mc_app_manifest_t s_loud = {
    .id = "test.loud", .name = "Loud", .version = "1.0.0", .caps = MC_CAP_NOTIFY | MC_CAP_EPD_REFRESH,
};

void test_gate(void)
{
    mc_app_t *app = NULL;

    /* calls before the gate is sealed */
    CHECK_EQ(mc_gate_notify_post(NULL, "x"), MC_ERR_INVALID_STATE);

    mc_shell_fill_gate_ops(&s_ops);
    CHECK_EQ(mc_gate_init(&s_ops), MC_OK);
    CHECK_EQ(mc_gate_init(&s_ops), MC_ERR_INVALID_STATE); /* sealed */

    /* op table */
    CHECK_STR(mc_gate_op_info(MC_OP_NOTIFY_POST)->name, "notify_post");
    CHECK_EQ(mc_gate_op_info(MC_OP_NOTIFY_POST)->required, MC_CAP_NOTIFY);
    CHECK(mc_gate_op_info(MC_OP_COUNT_) == NULL);
    for (int op = 0; op < MC_OP_COUNT_; op++) {
        CHECK(mc_gate_op_info((mc_gate_op_t)op)->name != NULL);
    }

    /* manifest checks */
    mc_app_manifest_t bad = s_quiet;
    bad.id = "Not Valid";
    CHECK_EQ(mc_gate_app_open(&bad, &app), MC_ERR_INVALID_ARG);
    bad = s_quiet;
    bad.caps = 1u << 31;
    CHECK_EQ(mc_gate_app_open(&bad, &app), MC_ERR_INVALID_ARG);

    /* missing capability */
    CHECK_EQ(mc_gate_app_open(&s_quiet, &app), MC_OK);
    CHECK_STR(mc_gate_app_id(app), "test.quiet");
    mc_app_t *dup = NULL;
    CHECK_EQ(mc_gate_app_open(&s_quiet, &dup), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_gate_notify_post(app, "hi"), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_app_denied(app), 1);
    CHECK_EQ(s_notify_calls, 0);

    /* unsupported op */
    int64_t now = 0;
    CHECK_EQ(mc_gate_time_now_ms(app, &now), MC_ERR_NOT_SUPPORTED);

    /* kv store is the app's own namespace */
    uint16_t v = 5;
    CHECK_EQ(mc_gate_kv_set(app, "v", &v, sizeof(v)), MC_OK);
    uint16_t r = 0;
    size_t len = sizeof(r);
    CHECK_EQ(mc_settings_get("test.quiet", "v", &r, &len), MC_OK);
    CHECK_EQ(r, 5);

    /* memory quota: 1 KiB PSRAM, no internal memory */
    CHECK(mc_gate_mem_alloc(app, MC_GATE_MEM_INTERNAL, 16) == NULL);
    void *a = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, 1000);
    CHECK(a != NULL);
    CHECK(mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, 100) == NULL);
    CHECK_EQ(mc_gate_app_mem_used(app, MC_GATE_MEM_PSRAM), 1000);

    /* closing releases leftover memory and frees the slot */
    mc_gate_app_close(app);
    CHECK(mc_gate_app_id(app) == NULL);
    CHECK_EQ(mc_gate_notify_post(app, "after close"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_app_open(&s_quiet, &app), MC_OK);
    CHECK_EQ(mc_gate_app_mem_used(app, MC_GATE_MEM_PSRAM), 0);
    mc_gate_app_close(app);

    /* with capability */
    CHECK_EQ(mc_gate_app_open(&s_loud, &app), MC_OK);
    CHECK_EQ(mc_gate_notify_post(app, "hello"), MC_OK);
    CHECK_EQ(s_notify_calls, 1);
    CHECK_STR(s_last_app, "test.loud");
    CHECK_STR(s_last_text, "hello");
    CHECK_EQ(mc_gate_app_denied(app), 0);
    /* has EPD_REFRESH, but the test ops provide no display */
    CHECK_EQ(mc_gate_display_full_refresh(app), MC_ERR_NOT_SUPPORTED);
    mc_gate_app_close(app);

    /* a context opened directly at the gate has no page */
    CHECK_EQ(mc_gate_app_open(&s_loud, &app), MC_OK);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "x", NULL), MC_ERR_NOT_SUPPORTED);
    mc_ui_event_t ev;
    CHECK_EQ(mc_gate_ui_next_event(app, &ev, 0), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_gate_ui_next_event(app, NULL, 0), MC_ERR_INVALID_ARG);
    mc_gate_app_close(app);

    /* full refresh, frontlight and system info without their capabilities */
    CHECK_EQ(mc_gate_app_open(&s_quiet, &app), MC_OK);
    CHECK_EQ(mc_gate_display_full_refresh(app), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_frontlight_set(app, true, 50), MC_ERR_DENIED);
    bool on;
    int level;
    CHECK_EQ(mc_gate_frontlight_get(app, &on, &level), MC_ERR_DENIED);
    mc_sysinfo_t si;
    CHECK_EQ(mc_gate_sysinfo(app, &si), MC_ERR_DENIED);
    mc_datetime_t dt;
    CHECK_EQ(mc_gate_time_local(app, &dt), MC_ERR_NOT_SUPPORTED); /* no cap needed, but no op in the test table */
    /* developer mode and store need SYSTEM and INSTALL */
    CHECK_EQ(mc_gate_devmode_get(app, &on), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_devmode_set(app, true), MC_ERR_DENIED);
    mc_store_info_t sinfo;
    mc_store_entry_t sentry;
    CHECK_EQ(mc_gate_store_load(app, &sinfo), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_store_entry(app, 0, &sentry), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_store_installed(app, 0, &sentry), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_store_install(app, "de.x"), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_store_remove(app, "de.x", false), MC_ERR_DENIED);
    /* canvas needs CANVAS; files of the package need nothing */
    uint8_t px[4] = {0};
    CHECK_EQ(mc_gate_canvas_show(app, true), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_canvas_draw(app, 0, 0, 4, 1, px, 1), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_canvas_fill(app, 0, 0, 1, 1, 0), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_canvas_flush(app), MC_ERR_DENIED);
    uint32_t asize = 0;
    size_t got = 0;
    CHECK_EQ(mc_gate_asset_size(app, "x.bin", &asize), MC_ERR_NOT_FOUND); /* no op in the test table */
    CHECK_EQ(mc_gate_asset_read(app, "x.bin", 0, px, sizeof(px), &got), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_gate_asset_read(app, NULL, 0, px, sizeof(px), &got), MC_ERR_INVALID_ARG);
    mc_gate_app_close(app);
    static const mc_app_manifest_t painter = {.id = "test.painter", .name = "P", .caps = MC_CAP_CANVAS, .psram_kib = 4};
    CHECK_EQ(mc_gate_app_open(&painter, &app), MC_OK);
    CHECK_EQ(mc_gate_canvas_draw(app, 0, 0, 5, 2, px, 3), MC_ERR_INVALID_ARG); /* needs 2 bytes per row */
    CHECK_EQ(mc_gate_canvas_draw(app, 0, 0, -1, 2, px, 4), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_canvas_draw(app, 0, 0, 4, 1, NULL, 0), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_canvas_fill(app, 0, 0, 1, 1, 4), MC_ERR_INVALID_ARG);
    /* wholly outside: nothing to do */
    CHECK_EQ(mc_gate_canvas_draw(app, MC_GATE_CANVAS_W, 0, 4, 1, px, 1), MC_OK);
    CHECK_EQ(mc_gate_canvas_fill(app, -10, -10, 10, 10, 0), MC_OK);
    CHECK_EQ(mc_gate_canvas_fill(app, INT32_MAX, 0, INT32_MAX, 1, 0), MC_OK);
    /* a context opened directly at the gate has no canvas */
    CHECK_EQ(mc_gate_canvas_show(app, true), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_gate_canvas_fill(app, 0, 0, 1, 1, 0), MC_ERR_NOT_SUPPORTED);
    mc_gate_app_close(app);
    static const mc_app_manifest_t store = {.id = "test.store", .name = "S", .caps = MC_CAP_INSTALL, .psram_kib = 4};
    CHECK_EQ(mc_gate_app_open(&store, &app), MC_OK);
    CHECK_EQ(mc_gate_store_load(app, &sinfo), MC_ERR_NOT_SUPPORTED); /* no op in the test table */
    CHECK_EQ(mc_gate_store_install(app, "Bad Id"), MC_ERR_INVALID_ARG);
    mc_gate_app_close(app);
}

/* Runs after test_fs_app (the card is there): writing a file in pieces. */
void test_gate_fs_writer(void)
{
    static const mc_app_manifest_t m = {.id = "test.writer", .name = "W", .caps = MC_CAP_SD, .psram_kib = 1};
    mc_app_t *app = NULL;
    uint32_t h1 = 0, h2 = 0, h3 = 0;
    char buf[16];
    size_t got = 0;
    CHECK_EQ(mc_gate_app_open(&m, &app), MC_OK);
    CHECK_EQ(mc_gate_fs_writer_open(app, "cache.bin", &h1), MC_OK);
    CHECK_EQ(mc_gate_fs_writer_append(app, h1, "Moos", 4), MC_OK);
    CHECK_EQ(mc_gate_fs_writer_append(app, h1, "polster", 7), MC_OK);
    /* not there before the commit */
    CHECK_EQ(mc_gate_fs_read(app, MC_FS_AREA_DATA, "cache.bin", 0, buf, sizeof(buf), &got), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_gate_fs_writer_close(app, h1, true), MC_OK);
    CHECK_EQ(mc_gate_fs_read(app, MC_FS_AREA_DATA, "cache.bin", 0, buf, sizeof(buf), &got), MC_OK);
    CHECK(got == 11 && memcmp(buf, "Moospolster", 11) == 0);
    CHECK_EQ(mc_gate_fs_writer_close(app, h1, true), MC_ERR_INVALID_ARG); /* closed */
    CHECK_EQ(mc_gate_fs_writer_append(app, 0, "x", 1), MC_ERR_INVALID_ARG);
    /* thrown away: the old file stays */
    CHECK_EQ(mc_gate_fs_writer_open(app, "cache.bin", &h1), MC_OK);
    CHECK_EQ(mc_gate_fs_writer_append(app, h1, "Flechte", 7), MC_OK);
    CHECK_EQ(mc_gate_fs_writer_close(app, h1, false), MC_OK);
    CHECK_EQ(mc_gate_fs_read(app, MC_FS_AREA_DATA, "cache.bin", 0, buf, sizeof(buf), &got), MC_OK);
    CHECK(got == 11 && memcmp(buf, "Moospolster", 11) == 0);
    CHECK_EQ(mc_gate_fs_writer_open(app, "../x", &h3), MC_ERR_INVALID_ARG);
    /* at most MC_GATE_FS_WRITERS; the app's end throws open ones away */
    CHECK_EQ(mc_gate_fs_writer_open(app, "a.bin", &h1), MC_OK);
    CHECK_EQ(mc_gate_fs_writer_open(app, "b.bin", &h2), MC_OK);
    CHECK(h1 != h2);
    CHECK_EQ(mc_gate_fs_writer_open(app, "c.bin", &h3), MC_ERR_FULL);
    CHECK_EQ(mc_gate_fs_writer_append(app, h1, "1", 1), MC_OK);
    mc_gate_app_close(app);
    CHECK_EQ(mc_gate_app_open(&m, &app), MC_OK);
    CHECK_EQ(mc_gate_fs_read(app, MC_FS_AREA_DATA, "a.bin", 0, buf, sizeof(buf), &got), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_gate_fs_writer_open(app, "a.bin", &h1), MC_OK); /* the slots are free again */
    CHECK_EQ(mc_gate_fs_writer_close(app, h1, false), MC_OK);

    /* gate ABI 0.21: a picture file is checked before the widget is made (this
     * context has no page, so a good one ends at the shell) */
    const uint8_t pic[] = {'M', 'C', 'I', '2', 5, 0, 2, 0, 0x1B, 0xC0, 0xFF, 0xC0};
    CHECK_EQ(mc_fs_app_write("test.writer", "pic.mci", pic, sizeof(pic), 0), MC_OK);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:pic.mci", NULL), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_fs_app_write("test.writer", "short.mci", pic, sizeof(pic) - 1, 0), MC_OK);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:short.mci", NULL), MC_ERR_INVALID_ARG);
    const uint8_t wide[] = {'M', 'C', 'I', '2', 0xC1, 0x01, 1, 0, 0}; /* 449 px */
    CHECK_EQ(mc_fs_app_write("test.writer", "wide.mci", wide, sizeof(wide), 0), MC_OK);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:wide.mci", NULL), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_app_write("test.writer", "png.mci", "\x89PNG\r\n\x1a\n\0\0\0", 11, 0), MC_OK);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:png.mci", NULL), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:fehlt.mci", NULL), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "asset:pic.mci", NULL), MC_ERR_NOT_FOUND); /* no package */
    CHECK_EQ(mc_gate_ui_set_image(app, 1, 5, 2, pic + 8, 4), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_gate_ui_set_image(app, 1, 5, 2, pic + 8, 3), MC_ERR_INVALID_ARG); /* rows of 2 bytes */
    CHECK_EQ(mc_gate_ui_set_image(app, 1, 0, 2, pic + 8, 4), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_ui_set_image(app, 1, 5, MC_GATE_IMAGE_MAX_H + 1, pic + 8, 4), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_ui_set_image(app, 1, 5, 2, NULL, 4), MC_ERR_INVALID_ARG);
    mc_gate_app_close(app);
    static const mc_app_manifest_t nosd = {.id = "test.nosd", .name = "N", .caps = 0, .psram_kib = 1};
    CHECK_EQ(mc_gate_app_open(&nosd, &app), MC_OK);
    CHECK_EQ(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:pic.mci", NULL), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_fs_writer_open(app, "x.bin", &h1), MC_ERR_DENIED);
    mc_gate_app_close(app);
    CHECK_EQ(mc_fs_remove_tree("/sd/data/test.writer"), MC_OK);
}

/* Runs after test_gate: the gate is sealed with s_ops. */
void test_app_hello(void)
{
    mc_app_t *app = NULL;
    CHECK_EQ(mc_gate_app_open(&app_hello_manifest, &app), MC_OK);

    CHECK_EQ(app_hello_main(app), MC_OK);
    CHECK_STR(s_last_app, "os.mosscode.hello");
    CHECK_STR(s_last_text, "Hallo von Mosscode, Start Nr. 1");

    CHECK_EQ(app_hello_main(app), MC_OK);
    CHECK_STR(s_last_text, "Hallo von Mosscode, Start Nr. 2");

    CHECK_EQ(mc_gate_app_mem_used(app, MC_GATE_MEM_PSRAM), 0); /* the app frees its buffer */
    CHECK_EQ(mc_gate_app_denied(app), 0);
    mc_gate_app_close(app);
}
