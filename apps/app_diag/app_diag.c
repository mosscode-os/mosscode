/* Device test: checks the hardware step by step for the bring-up of a new
 * device. Clock, battery, microSD and radio are checked at once; display,
 * touch, frontlight and buzzer ask the person in front of it. A battery log
 * writes a line a minute to akku.csv (for measuring how long it lasts). */
#include <stdio.h>
#include <string.h>

#include "app_diag.h"
#include "diag_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &diag_texts, T_##id)

const mc_app_manifest_t app_diag_manifest = {
    .id = "os.mosscode.diag",
    .name = "Gerätetest",
    .version = "0.1.0",
    .caps = MC_CAP_SYSTEM | MC_CAP_FRONTLIGHT | MC_CAP_NOTIFY | MC_CAP_SD | MC_CAP_CANVAS | MC_CAP_BACKGROUND,
    .psram_kib = 16,
    .stack_kib = 8,
    .icon = MC_ICON_INFO,
    .texts = &diag_texts,
    .name_text = T_TITLE,
};

enum { C_DISPLAY, C_TOUCH, C_CLOCK, C_BATTERY, C_SD, C_RADIO, C_LIGHT, C_BUZZER, C_COUNT };
enum { OPEN = 0, PASS, FAIL };
enum { LOG_LINES = 240, LOG_LINE = 40, LOG_EVERY_MS = 60000 };

static const unsigned NAMES[C_COUNT] = {T_CHECK_DISPLAY, T_CHECK_TOUCH, T_CHECK_CLOCK, T_CHECK_BATTERY,
                                        T_CHECK_SD,      T_CHECK_RADIO, T_CHECK_LIGHT, T_CHECK_BUZZER};

typedef struct {
    mc_ui_id_t summary, rows[C_COUNT], system, log, log_info;
    uint8_t result[C_COUNT];
    char detail[C_COUNT][96];
    bool logging;
    char log_text[LOG_LINES][LOG_LINE];
    unsigned log_count;
} diag_t;

static void num(char *buf, size_t size, long v)
{
    snprintf(buf, size, "%ld", v);
}

static void set_result(diag_t *d, int c, bool ok, const char *detail)
{
    d->result[c] = ok ? PASS : FAIL;
    snprintf(d->detail[c], sizeof(d->detail[c]), "%s", detail && detail[0] ? detail : T(OK));
}

static void show(diag_t *d)
{
    unsigned done = 0, failed = 0;
    for (int c = 0; c < C_COUNT; c++) {
        char t[160];
        snprintf(t, sizeof(t), "%s\n%s", mc_gate_text(s_app, &diag_texts, NAMES[c]),
                 d->result[c] == OPEN ? T(TAP) : d->detail[c]);
        mc_gate_ui_set_text(s_app, d->rows[c], t);
        mc_gate_ui_set_icon(s_app, d->rows[c], d->result[c] == PASS   ? MC_ICON_CHECK
                                               : d->result[c] == FAIL ? MC_ICON_WARNING
                                                                      : NULL);
        done += d->result[c] != OPEN;
        failed += d->result[c] == FAIL;
    }
    char a[12], b[12], f[12], t[96];
    num(a, sizeof(a), done);
    num(b, sizeof(b), C_COUNT);
    num(f, sizeof(f), failed);
    mc_text_fmt(t, sizeof(t), T(SUMMARY), a, b, f);
    mc_gate_ui_set_text(s_app, d->summary, t);
}

/* ---- checks without questions -------------------------------------------- */

static void check_clock(diag_t *d)
{
    mc_datetime_t now;
    if (mc_gate_time_local(s_app, &now) != MC_OK || now.year < 2025) {
        set_result(d, C_CLOCK, false, T(CLOCK_UNSET));
        return;
    }
    char dd[8], mm[8], yy[8], hm[16], t[64];
    snprintf(dd, sizeof(dd), "%02d", now.day);
    snprintf(mm, sizeof(mm), "%02d", now.month);
    snprintf(yy, sizeof(yy), "%04d", now.year);
    snprintf(hm, sizeof(hm), "%02d:%02d", now.hour, now.minute);
    mc_text_fmt(t, sizeof(t), T(CLOCK_TIME), dd, mm, yy, hm);
    set_result(d, C_CLOCK, true, t);
}

static void check_battery(diag_t *d)
{
    mc_power_info_t pi;
    if (mc_gate_power_info(s_app, &pi) != MC_OK || pi.battery_mv < 0) {
        set_result(d, C_BATTERY, false, T(BATTERY_UNKNOWN));
        return;
    }
    char v[24], p[12], t[64];
    snprintf(v, sizeof(v), "%d,%02d", pi.battery_mv / 1000, pi.battery_mv % 1000 / 10);
    num(p, sizeof(p), pi.battery_percent);
    mc_text_fmt(t, sizeof(t), pi.charging == 1 ? T(BATTERY_CHARGING) : T(BATTERY_VALUE), v, p);
    /* A Li-ion cell outside 3.0..4.35 V means a wrong reading, not a battery. */
    set_result(d, C_BATTERY, pi.battery_mv >= 3000 && pi.battery_mv <= 4350, t);
}

static void check_sd(diag_t *d)
{
    static const char probe[] = "Mosscode device test\n";
    char back[sizeof(probe)] = "";
    size_t got = 0;
    mc_err_t err = mc_gate_fs_write(s_app, "geraetetest.txt", probe, sizeof(probe) - 1);
    if (err == MC_OK) {
        err = mc_gate_fs_read(s_app, MC_FS_AREA_DATA, "geraetetest.txt", 0, back, sizeof(back) - 1, &got);
    }
    if (err == MC_OK && (got != sizeof(probe) - 1 || memcmp(back, probe, got) != 0)) {
        err = MC_ERR_IO;
    }
    char t[96];
    mc_text_fmt(t, sizeof(t), T(SD_FAIL), mc_err_name(err));
    set_result(d, C_SD, err == MC_OK, err == MC_OK ? NULL : t);
}

static void check_radio(diag_t *d)
{
    mc_gate_radio_t r;
    if (mc_gate_radio_get(s_app, &r) != MC_OK || !r.ready) {
        set_result(d, C_RADIO, false, T(RADIO_FAIL));
        return;
    }
    char mhz[24], rx[12], tx[12], t[96];
    snprintf(mhz, sizeof(mhz), "%u,%03u", (unsigned)(r.freq_khz / 1000), (unsigned)(r.freq_khz % 1000));
    num(rx, sizeof(rx), (long)r.rx);
    num(tx, sizeof(tx), (long)r.tx);
    mc_text_fmt(t, sizeof(t), T(RADIO_VALUE), mhz, rx, tx);
    set_result(d, C_RADIO, true, t);
}

/* ---- interaction ------------------------------------------------------------ */

/* Waits for the next event (or the timeout: kind 0); false on
 * QUIT or an error (the caller then ends). */
static bool next(mc_ui_event_t *ev, uint32_t timeout)
{
    mc_err_t err = mc_gate_ui_next_event(s_app, ev, timeout);
    if (err == MC_ERR_TIMEOUT) {
        memset(ev, 0, sizeof(*ev));
        return true;
    }
    return err == MC_OK && ev->kind != MC_UI_EV_QUIT;
}

/* A question with Yes/No under the page; -1 if the app has to end. */
static int ask(const char *question)
{
    mc_ui_id_t card, yes, no;
    if (mc_gate_ui_add(s_app, MC_UI_ROOT, MC_UI_CARD, NULL, &card) != MC_OK ||
        mc_gate_ui_add(s_app, card, MC_UI_TEXT, question, NULL) != MC_OK ||
        mc_gate_ui_add(s_app, card, MC_UI_BUTTON, T(YES), &yes) != MC_OK ||
        mc_gate_ui_add(s_app, card, MC_UI_BUTTON, T(NO), &no) != MC_OK) {
        return 0;
    }
    int answer = -1;
    mc_ui_event_t ev;
    while (answer < 0 && next(&ev, MC_UI_WAIT_FOREVER)) {
        if (ev.kind == MC_UI_EV_CLICK && (ev.id == yes || ev.id == no)) {
            answer = ev.id == yes;
        }
    }
    mc_gate_ui_remove(s_app, card);
    return answer;
}

/* Waits for a tap on the canvas; false if the app has to end. */
static bool wait_tap(int *x, int *y)
{
    mc_ui_event_t ev;
    while (next(&ev, MC_UI_WAIT_FOREVER)) {
        if (ev.kind == MC_UI_EV_TAP) {
            *x = (int)((uint32_t)ev.value >> 16);
            *y = (int)((uint32_t)ev.value & 0xFFFF);
            return true;
        }
    }
    return false;
}

static void cross(int x, int y)
{
    mc_gate_canvas_fill(s_app, x - 30, y - 3, 60, 6, MC_GATE_CANVAS_BLACK);
    mc_gate_canvas_fill(s_app, x - 3, y - 30, 6, 60, MC_GATE_CANVAS_BLACK);
}

static bool test_display(diag_t *d)
{
    mc_gate_canvas_show(s_app, true);
    mc_gate_canvas_fill(s_app, 0, 0, MC_GATE_CANVAS_W, MC_GATE_CANVAS_H, MC_GATE_CANVAS_WHITE);
    mc_gate_canvas_fill(s_app, 0, 0, 100, 100, MC_GATE_CANVAS_BLACK);
    for (int l = 0; l < 4; l++) {
        mc_gate_canvas_fill(s_app, l * (MC_GATE_CANVAS_W / 4), 560, MC_GATE_CANVAS_W / 4, 240, (uint32_t)l);
    }
    mc_gate_canvas_flush(s_app);
    mc_gate_display_full_refresh(s_app); /* grey levels need a full refresh */
    int x, y;
    bool go_on = wait_tap(&x, &y);
    mc_gate_canvas_show(s_app, false);
    int a = go_on ? ask(T(DISPLAY_ASK)) : -1;
    if (a >= 0) {
        set_result(d, C_DISPLAY, a == 1, a == 1 ? NULL : T(DISPLAY_WRONG));
    }
    return a >= 0;
}

/* Taps on three crosses (top left, top right, bottom left) show whether the
 * touch axes are mirrored or swapped. */
static bool test_touch(diag_t *d)
{
    static const int TX[3] = {60, 420, 60}, TY[3] = {60, 60, 740};
    int x[3], y[3];
    mc_gate_canvas_show(s_app, true);
    for (int i = 0; i < 3; i++) {
        mc_gate_canvas_fill(s_app, 0, 0, MC_GATE_CANVAS_W, MC_GATE_CANVAS_H, MC_GATE_CANVAS_WHITE);
        cross(TX[i], TY[i]);
        mc_gate_canvas_flush(s_app);
        if (!wait_tap(&x[i], &y[i])) {
            return false;
        }
    }
    mc_gate_canvas_show(s_app, false);
    int rx = x[1] - x[0], ry = y[1] - y[0]; /* should be (+360, 0) */
    int dx = x[2] - x[0], dy = y[2] - y[0]; /* should be (0, +680) */
    char what[64] = "", t[96];
    if ((ry < 0 ? -ry : ry) > (rx < 0 ? -rx : rx)) {
        snprintf(what, sizeof(what), "%s", T(TOUCH_SWAPPED));
    } else {
        if (rx < 0) {
            snprintf(what, sizeof(what), "%s", T(TOUCH_MIRROR_X));
        }
        if (dy < 0) {
            snprintf(what + strlen(what), sizeof(what) - strlen(what), "%s%s", what[0] ? ", " : "",
                     T(TOUCH_MIRROR_Y));
        }
    }
    (void)dx;
    int worst = 0;
    for (int i = 0; i < 3; i++) {
        int e = (x[i] - TX[i] < 0 ? TX[i] - x[i] : x[i] - TX[i]) + (y[i] - TY[i] < 0 ? TY[i] - y[i] : y[i] - TY[i]);
        worst = e > worst ? e : worst;
    }
    if (!what[0] && worst > 80) {
        char px[12];
        num(px, sizeof(px), worst);
        mc_text_fmt(what, sizeof(what), T(TOUCH_OFFSET), px);
    }
    if (what[0]) {
        mc_text_fmt(t, sizeof(t), T(TOUCH_FIX), what);
    }
    set_result(d, C_TOUCH, !what[0], what[0] ? t : NULL);
    return true;
}

static bool test_light(diag_t *d)
{
    bool on = false;
    int level = 50;
    mc_gate_frontlight_get(s_app, &on, &level);
    mc_gate_frontlight_set(s_app, true, 100);
    mc_ui_event_t ev;
    bool go_on = next(&ev, 1500);
    if (go_on) {
        mc_gate_frontlight_set(s_app, true, 10);
        go_on = next(&ev, 1500);
    }
    mc_gate_frontlight_set(s_app, on, level);
    int a = go_on ? ask(T(LIGHT_ASK)) : -1;
    if (a >= 0) {
        set_result(d, C_LIGHT, a == 1, a == 1 ? NULL : T(LIGHT_WRONG));
    }
    return a >= 0;
}

static bool test_buzzer(diag_t *d, mc_ui_id_t hint)
{
    mc_gate_ui_set_text(s_app, hint, T(BUZZER_HINT));
    mc_gate_timer_start(s_app, 1); /* rings like a timer, with its notice */
    int a = ask(T(BUZZER_ASK));
    mc_gate_ui_set_text(s_app, hint, T(INTRO));
    if (a >= 0) {
        set_result(d, C_BUZZER, a == 1, a == 1 ? NULL : T(BUZZER_WRONG));
    }
    return a >= 0;
}

/* ---- battery log -------------------------------------------------------------- */

static void log_line(diag_t *d)
{
    mc_sysinfo_t si = {0};
    mc_power_info_t pi = {0};
    mc_gate_sysinfo(s_app, &si);
    mc_gate_power_info(s_app, &pi);
    if (d->log_count == LOG_LINES) { /* keep the newest */
        memmove(d->log_text[0], d->log_text[1], sizeof(d->log_text[0]) * (LOG_LINES - 1));
        d->log_count--;
    }
    snprintf(d->log_text[d->log_count++], LOG_LINE, "%u;%d;%d;%d\n", (unsigned)si.uptime_s, pi.battery_mv,
             pi.battery_percent, pi.charging);
    static char file[LOG_LINES * LOG_LINE + 40];
    size_t len = (size_t)snprintf(file, sizeof(file), "uptime_s;mv;percent;charging\n");
    for (unsigned i = 0; i < d->log_count; i++) {
        len += (size_t)snprintf(file + len, sizeof(file) - len, "%s", d->log_text[i]);
    }
    mc_gate_fs_write(s_app, "akku.csv", file, len);
    char n[12], t[64];
    num(n, sizeof(n), (long)d->log_count);
    mc_text_fmt(t, sizeof(t), T(LOG_COUNT), n);
    mc_gate_ui_set_text(s_app, d->log_info, t);
}

static void show_system(diag_t *d)
{
    mc_sysinfo_t si;
    if (mc_gate_sysinfo(s_app, &si) != MC_OK) {
        return;
    }
    char abi[16], up[12], t[96];
    snprintf(abi, sizeof(abi), "%u.%u", si.abi_major, si.abi_minor);
    num(up, sizeof(up), (long)(si.uptime_s / 60));
    mc_text_fmt(t, sizeof(t), T(SYSTEM), si.os_version, abi, up);
    mc_gate_ui_set_text(s_app, d->system, t);
}

mc_err_t app_diag_main(mc_app_t *app)
{
    s_app = app;
    static diag_t d;
    memset(&d, 0, sizeof(d));
    mc_ui_id_t list, card, intro;
    mc_err_t err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_HEADING, T(TITLE), NULL);
    if (err != MC_OK) {
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, T(INTRO), &intro);
    mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &d.summary);
    mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_LIST, NULL, &list);
    for (int c = 0; c < C_COUNT; c++) {
        mc_gate_ui_add(app, list, MC_UI_LIST_ITEM, "", &d.rows[c]);
    }
    mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &card);
    mc_gate_ui_add(app, card, MC_UI_SWITCH, T(LOG), &d.log);
    mc_gate_ui_add(app, card, MC_UI_TEXT, T(LOG_HINT), &d.log_info);
    mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &d.system);

    check_clock(&d);
    check_battery(&d);
    check_sd(&d);
    check_radio(&d);
    show(&d);
    show_system(&d);

    uint32_t last_log_s = 0;
    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, d.logging ? 5000 : MC_UI_WAIT_FOREVER);
        if (err == MC_ERR_TIMEOUT || err == MC_OK) {
            mc_sysinfo_t si;
            if (d.logging && mc_gate_sysinfo(app, &si) == MC_OK && si.uptime_s - last_log_s >= LOG_EVERY_MS / 1000) {
                last_log_s = si.uptime_s;
                log_line(&d);
            }
        }
        if (err == MC_ERR_TIMEOUT) {
            continue;
        }
        if (err != MC_OK) {
            return err;
        }
        bool go_on = true;
        switch (ev.kind) {
        case MC_UI_EV_QUIT:
            return MC_OK;
        case MC_UI_EV_FOREGROUND:
            check_clock(&d);
            check_battery(&d);
            check_radio(&d);
            show(&d);
            show_system(&d);
            break;
        case MC_UI_EV_CHANGE:
            if (ev.id == d.log) {
                d.logging = ev.value != 0;
                if (d.logging) {
                    log_line(&d);
                    mc_sysinfo_t si;
                    last_log_s = mc_gate_sysinfo(app, &si) == MC_OK ? si.uptime_s : 0;
                }
            }
            break;
        case MC_UI_EV_CLICK:
            if (ev.id == d.rows[C_DISPLAY]) {
                go_on = test_display(&d);
            } else if (ev.id == d.rows[C_TOUCH]) {
                go_on = test_touch(&d);
            } else if (ev.id == d.rows[C_LIGHT]) {
                go_on = test_light(&d);
            } else if (ev.id == d.rows[C_BUZZER]) {
                go_on = test_buzzer(&d, intro);
            } else if (ev.id == d.rows[C_CLOCK]) {
                check_clock(&d);
            } else if (ev.id == d.rows[C_BATTERY]) {
                check_battery(&d);
            } else if (ev.id == d.rows[C_SD]) {
                check_sd(&d);
            } else if (ev.id == d.rows[C_RADIO]) {
                check_radio(&d);
            }
            show(&d);
            break;
        default:
            break;
        }
        if (!go_on) {
            return MC_OK; /* QUIT during a test */
        }
    }
}
