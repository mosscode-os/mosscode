#include <string.h>

#include "mc_display.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mutex.h"
#include "mc_sem.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "mc_display_lvgl.h"

static const char *TAG = "mc_display";

typedef struct {
    int x0, y0, x1, y1; /* inclusive */
} bounds_t;

static mc_display_panel_t s_panel;
static mc_mem_quota_t s_quota;
static uint8_t *s_fb;

/* Dirty area of the framebuffer (under the UI lock); empty if s_dirty is false. */
static bool s_dirty;
static int s_x0, s_y0, s_x1, s_y1;

/* Planner state and statistics, under s_state. */
static mc_mutex_t s_state;
static bool s_first;
static mc_display_stats_t s_stats;
static mc_display_mode_t s_mode;
static bool s_crisp; /* text without gray edges (atomic: read by the UI thread) */
static bool s_page_mode;

static const char *SETTINGS_OWNER = "os.display";

/* Refresh task (when started): flushes copy the framebuffer into s_snap and
 * queue a request; the task refreshes from its own copy s_work. Requests
 * that come in while the panel is busy are merged into one. Under s_state. */
static bool s_async;
static uint8_t *s_snap, *s_work;
static mc_sem_t s_rq_sem;
static bool s_rq_pending, s_rq_force, s_busy;
static bounds_t s_rq;

static void merge(bounds_t *into, bool *has, bounds_t b)
{
    if (!*has) {
        *into = b;
        *has = true;
        return;
    }
    if (b.x0 < into->x0) into->x0 = b.x0;
    if (b.y0 < into->y0) into->y0 = b.y0;
    if (b.x1 > into->x1) into->x1 = b.x1;
    if (b.y1 > into->y1) into->y1 = b.y1;
}

bool mc_display_ready(void)
{
    return s_fb != NULL;
}

static void mark_dirty(int x0, int y0, int x1, int y1)
{
    if (!s_dirty) {
        s_x0 = x0, s_y0 = y0, s_x1 = x1, s_y1 = y1;
        s_dirty = true;
        return;
    }
    if (x0 < s_x0) s_x0 = x0;
    if (y0 < s_y0) s_y0 = y0;
    if (x1 > s_x1) s_x1 = x1;
    if (y1 > s_y1) s_y1 = y1;
}

mc_err_t mc_display_init(const mc_display_panel_t *panel)
{
    if (!panel || !panel->refresh) {
        return MC_ERR_INVALID_ARG;
    }
    if (s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    /* framebuffer, LVGL draw buffer and the two copies of the refresh task */
    mc_mem_quota_init(&s_quota, "os.display", MC_DISPLAY_FB_BYTES + MC_DISPLAY_LVGL_BUF_BYTES,
                      3 * MC_DISPLAY_FB_BYTES + MC_DISPLAY_LVGL_BUF_BYTES);
    s_fb = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_DISPLAY_FB_BYTES);
    if (!s_fb) {
        MC_LOGW(TAG, "no PSRAM for the framebuffer, using internal RAM");
        s_fb = mc_mem_alloc(&s_quota, MC_MEM_INTERNAL, MC_DISPLAY_FB_BYTES);
    }
    if (!s_fb) {
        return MC_ERR_NO_MEM;
    }
    s_panel = *panel;
    mc_mutex_init(&s_state);
    memset(s_fb, 0xFF, MC_DISPLAY_FB_BYTES); /* white */
    memset(&s_stats, 0, sizeof(s_stats));
    s_first = true;
    uint8_t mode = MC_DISPLAY_MODE_WINDOW;
    size_t len = sizeof(mode);
    if (mc_settings_get(SETTINGS_OWNER, "mode", &mode, &len) != MC_OK || len != sizeof(mode) ||
        mode >= MC_DISPLAY_MODE_COUNT) {
        mode = MC_DISPLAY_MODE_WINDOW;
    }
    s_mode = (mc_display_mode_t)mode;
    uint8_t crisp = 0;
    len = sizeof(crisp);
    if (mc_settings_get(SETTINGS_OWNER, "crisp", &crisp, &len) == MC_OK && len == sizeof(crisp) && crisp == 1) {
        __atomic_store_n(&s_crisp, true, __ATOMIC_RELAXED);
    }
    if (s_mode != MC_DISPLAY_MODE_WINDOW) {
        MC_LOGW(TAG, "refresh mode %d from the settings", (int)s_mode);
    }
    mark_dirty(0, 0, MC_DISPLAY_W - 1, MC_DISPLAY_H - 1);
    mc_err_t err = mc_display_lvgl_init(&s_quota);
    if (err != MC_OK) {
        MC_LOGE(TAG, "LVGL init failed: %s", mc_err_name(err));
    }
    return err;
}

static inline void locate(int x, int y, size_t *byte, unsigned *shift)
{
    size_t i = (size_t)y * MC_DISPLAY_W + (size_t)x;
    *byte = i >> 2;
    *shift = (3u - (unsigned)(i & 3u)) * 2u;
}

mc_gray_t mc_display_get_pixel(int x, int y)
{
    if (!s_fb || x < 0 || y < 0 || x >= MC_DISPLAY_W || y >= MC_DISPLAY_H) {
        return MC_GRAY_WHITE;
    }
    size_t byte;
    unsigned shift;
    locate(x, y, &byte, &shift);
    return (mc_gray_t)((s_fb[byte] >> shift) & 3u);
}

void mc_display_set_pixel(int x, int y, mc_gray_t gray)
{
    if (!s_fb || x < 0 || y < 0 || x >= MC_DISPLAY_W || y >= MC_DISPLAY_H) {
        return;
    }
    size_t byte;
    unsigned shift;
    locate(x, y, &byte, &shift);
    uint8_t old = s_fb[byte];
    uint8_t val = (uint8_t)((old & ~(3u << shift)) | (((unsigned)gray & 3u) << shift));
    if (val != old) {
        s_fb[byte] = val;
        mark_dirty(x, y, x, y);
    }
}

void mc_display_fill_rect(mc_rect_t r, mc_gray_t gray)
{
    int x0 = r.x < 0 ? 0 : r.x;
    int y0 = r.y < 0 ? 0 : r.y;
    int x1 = r.x + r.w > MC_DISPLAY_W ? MC_DISPLAY_W : r.x + r.w;
    int y1 = r.y + r.h > MC_DISPLAY_H ? MC_DISPLAY_H : r.y + r.h;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            mc_display_set_pixel(x, y, gray);
        }
    }
}

void mc_display_clear(mc_gray_t gray)
{
    mc_display_fill_rect((mc_rect_t){0, 0, MC_DISPLAY_W, MC_DISPLAY_H}, gray);
}

static bool has_gray(const uint8_t *fb, bounds_t b)
{
    for (int y = b.y0; y <= b.y1; y++) {
        for (int x = b.x0; x <= b.x1; x++) {
            size_t byte;
            unsigned shift;
            locate(x, y, &byte, &shift);
            unsigned g = (fb[byte] >> shift) & 3u;
            if (g == MC_GRAY_DARK || g == MC_GRAY_LIGHT) {
                return true;
            }
        }
    }
    return false;
}

/* Caller holds s_state. */
static mc_refresh_t plan_locked(bool force_full, const uint8_t *fb, bounds_t b)
{
    if (force_full || s_first || s_mode == MC_DISPLAY_MODE_FULL ||
        s_stats.partial_since_full >= MC_DISPLAY_PARTIAL_LIMIT) {
        return MC_REFRESH_FULL;
    }
    long area = (long)(b.x1 - b.x0 + 1) * (b.y1 - b.y0 + 1);
    if (!s_page_mode && area * 100 >= (long)MC_DISPLAY_W * MC_DISPLAY_H * MC_DISPLAY_FULL_AREA_PCT) {
        return MC_REFRESH_FULL;
    }
    return s_panel.partial_gray && has_gray(fb, b) ? MC_REFRESH_GRAY : MC_REFRESH_FAST;
}

/* Plans and runs one refresh of @p fb (changed area @p b). */
static mc_err_t refresh(bool force_full, const uint8_t *fb, bounds_t b, mc_refresh_t *done)
{
    mc_mutex_lock(&s_state);
    mc_refresh_t mode = plan_locked(force_full, fb, b);
    bool frame = s_mode == MC_DISPLAY_MODE_FRAME;
    mc_mutex_unlock(&s_state);
    mc_rect_t area = {0, 0, MC_DISPLAY_W, MC_DISPLAY_H};
    if (mode != MC_REFRESH_FULL && !frame) {
        area = (mc_rect_t){b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1};
    }

    mc_err_t err = s_panel.refresh(s_panel.ctx, mode, area, fb);
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s refresh failed: %s", mc_refresh_name(mode), mc_err_name(err));
        return err;
    }

    mc_mutex_lock(&s_state);
    switch (mode) {
    case MC_REFRESH_FULL:
        s_stats.full++;
        s_stats.partial_since_full = 0;
        break;
    case MC_REFRESH_GRAY:
        s_stats.gray++;
        s_stats.partial_since_full++;
        break;
    case MC_REFRESH_FAST:
        s_stats.fast++;
        s_stats.partial_since_full++;
        break;
    case MC_REFRESH_NONE:
        break;
    }
    s_first = false;
    mc_mutex_unlock(&s_state);
    if (done) {
        *done = mode;
    }
    return MC_OK;
}

mc_err_t mc_display_flush(bool force_full, mc_refresh_t *done)
{
    if (done) {
        *done = MC_REFRESH_NONE;
    }
    if (!s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    /* Nothing changed: no refresh, unless a full one is asked for. */
    if (!s_dirty && !force_full) {
        return MC_OK;
    }
    bounds_t b = {s_x0, s_y0, s_x1, s_y1};
    if (!s_dirty) {
        b = (bounds_t){0, 0, MC_DISPLAY_W - 1, MC_DISPLAY_H - 1};
    }
    if (!s_async) {
        mc_err_t err = refresh(force_full, s_fb, b, done);
        if (err == MC_OK) {
            s_dirty = false; /* else keep the dirty area for the next try */
        }
        return err;
    }
    /* Hand the picture to the refresh task and return at once. */
    mc_mutex_lock(&s_state);
    merge(&s_rq, &s_rq_pending, b);
    s_rq_force |= force_full;
    memcpy(s_snap, s_fb, MC_DISPLAY_FB_BYTES);
    mc_mutex_unlock(&s_state);
    s_dirty = false;
    mc_sem_give(&s_rq_sem);
    return MC_OK;
}

static void refresh_task(void *arg)
{
    (void)arg;
    for (;;) {
        mc_sem_take(&s_rq_sem, MC_SEM_FOREVER);
        mc_mutex_lock(&s_state);
        if (!s_rq_pending) {
            mc_mutex_unlock(&s_state); /* merged into an earlier refresh */
            continue;
        }
        bounds_t b = s_rq;
        bool force = s_rq_force;
        memcpy(s_work, s_snap, MC_DISPLAY_FB_BYTES);
        s_rq_pending = false;
        s_rq_force = false;
        s_busy = true;
        mc_mutex_unlock(&s_state);

        mc_err_t err = refresh(force, s_work, b, NULL);

        mc_mutex_lock(&s_state);
        if (err != MC_OK) {
            /* Retry with the next change; the snapshot is at least as new. */
            merge(&s_rq, &s_rq_pending, b);
            s_rq_force |= force;
        }
        s_busy = false;
        mc_mutex_unlock(&s_state);
    }
}

mc_err_t mc_display_refresh_start_task(void)
{
    if (!s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    if (s_async) {
        return MC_ERR_INVALID_STATE;
    }
    s_snap = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_DISPLAY_FB_BYTES);
    s_work = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_DISPLAY_FB_BYTES);
    if (!s_snap || !s_work) {
        mc_mem_free(&s_quota, s_snap);
        mc_mem_free(&s_quota, s_work);
        s_snap = s_work = NULL;
        return MC_ERR_NO_MEM;
    }
    mc_sem_init(&s_rq_sem);
    mc_task_params_t p = {
        .owner = "os",
        .name = "epd",
        .fn = refresh_task,
        .stack_bytes = 4096,
        .priority = 5,
    };
    mc_err_t err = mc_tasks_start(&p);
    if (err == MC_OK) {
        mc_display_ui_lock();
        s_async = true; /* flushes run under the UI lock */
        mc_display_ui_unlock();
    }
    return err;
}

bool mc_display_refresh_idle(uint32_t timeout_ms)
{
    if (!s_fb) {
        return true;
    }
    for (uint32_t waited = 0;; waited += 5) {
        mc_mutex_lock(&s_state);
        bool idle = !s_rq_pending && !s_busy;
        mc_mutex_unlock(&s_state);
        if (idle) {
            return true;
        }
        if (waited >= timeout_ms) {
            return false;
        }
        mc_tasks_sleep_ms(5);
    }
}

mc_err_t mc_display_set_crisp_text(bool on)
{
    if (!s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    uint8_t v = on ? 1 : 0;
    mc_err_t err = mc_settings_set(SETTINGS_OWNER, "crisp", &v, sizeof(v));
    __atomic_store_n(&s_crisp, on, __ATOMIC_RELAXED);
    mc_display_lvgl_invalidate(); /* draw it all again the new way */
    return err;
}

bool mc_display_crisp_text(void)
{
    return __atomic_load_n(&s_crisp, __ATOMIC_RELAXED);
}

mc_gray_t mc_display_gray_from_l8_crisp(uint8_t v)
{
    /* The four levels themselves are surfaces (light gray circles, bars) and
     * stay; anything between is an edge of text or a line: black or white. */
    if (v == 0 || v == 85 || v == 170 || v == 255) {
        return (mc_gray_t)(v / 85u);
    }
    return v < 128 ? MC_GRAY_BLACK : MC_GRAY_WHITE;
}

mc_gray_t mc_display_gray_from_l8(uint8_t v)
{
    /* Round to the nearest level (0, 85, 170, 255) instead of cutting off the
     * low bits; keeps more of the anti-aliasing of text. */
    return (mc_gray_t)(((unsigned)v * 3u + 127u) / 255u);
}

void mc_display_get_stats(mc_display_stats_t *out)
{
    if (out && s_fb) {
        mc_mutex_lock(&s_state);
        *out = s_stats;
        mc_mutex_unlock(&s_state);
    } else if (out) {
        memset(out, 0, sizeof(*out));
    }
}

mc_err_t mc_display_set_mode(mc_display_mode_t mode)
{
    if ((unsigned)mode >= MC_DISPLAY_MODE_COUNT) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    uint8_t v = (uint8_t)mode;
    mc_err_t err = mc_settings_set(SETTINGS_OWNER, "mode", &v, sizeof(v));
    if (err != MC_OK) {
        MC_LOGW(TAG, "refresh mode not stored: %s", mc_err_name(err)); /* applies until the next boot */
    }
    mc_mutex_lock(&s_state);
    if (s_mode != mode) {
        s_mode = mode;
        s_first = true; /* start clean in the new mode */
    }
    mc_mutex_unlock(&s_state);
    return err;
}

void mc_display_set_page_mode(bool on)
{
    if (!s_fb) {
        return;
    }
    mc_mutex_lock(&s_state);
    s_page_mode = on;
    mc_mutex_unlock(&s_state);
}

mc_display_mode_t mc_display_get_mode(void)
{
    if (!s_fb) {
        return MC_DISPLAY_MODE_WINDOW;
    }
    mc_mutex_lock(&s_state);
    mc_display_mode_t mode = s_mode;
    mc_mutex_unlock(&s_state);
    return mode;
}

const char *mc_refresh_name(mc_refresh_t mode)
{
    switch (mode) {
    case MC_REFRESH_NONE: return "none";
    case MC_REFRESH_FAST: return "fast";
    case MC_REFRESH_GRAY: return "gray";
    case MC_REFRESH_FULL: return "full";
    }
    return "?";
}
