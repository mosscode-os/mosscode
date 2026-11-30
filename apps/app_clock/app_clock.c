/* Clock: large time, date and uptime, a countdown timer and daily alarms.
 * Updates once a minute, or every second when "Sekunden anzeigen" is on
 * (shows the refresh planner at work). The timer shows when it ends instead
 * of counting down, so the E-paper does not refresh every second. */
#include <stdio.h>
#include <string.h>

#include "app_clock.h"
#include "clock_app_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &clock_app_texts, T_##id)

const mc_app_manifest_t app_clock_manifest = {
    .id = "os.mosscode.clock",
    .name = "Uhr",
    .version = "0.2.0",
    .caps = MC_CAP_NOTIFY, /* alarms and timer ring with a notification */
    .psram_kib = 0,
    .stack_kib = 6,
    .icon = MC_ICON_CLOCK,
    .texts = &clock_app_texts,
    .name_text = T_TITLE,
};

static const struct {
    uint32_t s;
    const char *text;
} TIMERS[] = {{60, "1 min"}, {300, "5 min"}, {600, "10 min"}, {1800, "30 min"}};
#define TIMERS_N (sizeof(TIMERS) / sizeof(TIMERS[0]))

typedef struct {
    mc_app_t *app;
    mc_ui_id_t time, date, uptime, seconds;
    mc_ui_id_t timer_text, timer_chips, timer_stop;
    mc_ui_id_t alarm_list, alarm_items[MC_GATE_ALARM_MAX], alarm_input, alarm_clean, alarm_text;
    int alarm_index[MC_GATE_ALARM_MAX];
    int alarm_n;
    bool with_seconds;
} page_t;

/* "7:30", "07.30" or "730" -> hour and minute. */
static bool parse_time(const char *s, int *h, int *m)
{
    int d[4], n = 0;
    bool sep = false;
    for (; *s; s++) {
        if (*s >= '0' && *s <= '9') {
            if (n == 4) {
                return false;
            }
            d[n++] = *s - '0';
        } else if ((*s == ':' || *s == '.') && !sep && n > 0) {
            sep = true;
            if (n == 1) { /* "7:30" */
                d[1] = d[0];
                d[0] = 0;
                n = 2;
            }
        } else if (*s != ' ') {
            return false;
        }
    }
    if (n == 3) { /* "730" */
        d[3] = d[2];
        d[2] = d[1];
        d[1] = d[0];
        d[0] = 0;
        n = 4;
    }
    if (n != 4) {
        return false;
    }
    *h = d[0] * 10 + d[1];
    *m = d[2] * 10 + d[3];
    return *h <= 23 && *m <= 59;
}

static void show_timer(page_t *p)
{
    uint32_t left = 0;
    char t[64];
    mc_datetime_t now;
    if (mc_gate_timer_left(p->app, &left) != MC_OK || left == 0) {
        mc_text_copy(t, sizeof(t), T(TIMER_NONE));
    } else if (mc_gate_time_local(p->app, &now) == MC_OK) {
        int end = (now.hour * 3600 + now.minute * 60 + now.second + (int)left) % 86400;
        char clock[16];
        snprintf(clock, sizeof(clock), "%02d:%02d:%02d", end / 3600, end / 60 % 60, end % 60);
        mc_text_fmt(t, sizeof(t), T(TIMER_UNTIL), clock);
    } else {
        char min[16];
        snprintf(min, sizeof(min), "%u", (unsigned)((left + 59) / 60));
        mc_text_fmt(t, sizeof(t), T(TIMER_LEFT), min);
    }
    mc_gate_ui_set_text(p->app, p->timer_text, t);
}

static void show_alarms(page_t *p)
{
    for (int i = 0; i < p->alarm_n; i++) {
        mc_gate_ui_remove(p->app, p->alarm_items[i]);
    }
    p->alarm_n = 0;
    for (int i = 0; i < MC_GATE_ALARM_MAX; i++) {
        mc_gate_alarm_t a;
        if (mc_gate_alarm_get(p->app, i, &a) != MC_OK || !a.used) {
            continue;
        }
        char t[48];
        char hh[8], mm[8];
        snprintf(hh, sizeof(hh), "%d", a.hour);
        snprintf(mm, sizeof(mm), "%02d", a.minute);
        mc_text_fmt(t, sizeof(t), T(ALARM_ITEM), hh, mm, a.on ? T(ALARM_ON) : T(ALARM_OFF));
        p->alarm_index[p->alarm_n] = i;
        mc_ui_id_t id = 0;
        mc_gate_ui_add(p->app, p->alarm_list, MC_UI_LIST_ITEM, t, &id);
        mc_gate_ui_set_icon(p->app, id, a.on ? MC_ICON_BELL : MC_ICON_MOON);
        p->alarm_items[p->alarm_n++] = id;
    }
    mc_gate_ui_set_text(p->app, p->alarm_text,
                        p->alarm_n ? T(ALARM_HINT) : T(ALARM_NONE));
}

static void add_alarm(page_t *p, const char *text)
{
    int h, m;
    if (!parse_time(text, &h, &m)) {
        mc_gate_ui_set_text(p->app, p->alarm_text, T(ALARM_INVALID));
        return;
    }
    for (int i = 0; i < MC_GATE_ALARM_MAX; i++) {
        mc_gate_alarm_t a;
        if (mc_gate_alarm_get(p->app, i, &a) == MC_OK && !a.used) {
            a = (mc_gate_alarm_t){.used = true, .on = true, .hour = (uint8_t)h, .minute = (uint8_t)m,
                                  .days = MC_GATE_ALARM_DAILY};
            mc_gate_alarm_set(p->app, i, &a);
            show_alarms(p);
            return;
        }
    }
    mc_gate_ui_set_text(p->app, p->alarm_text, T(ALARM_FULL));
}

/* Shows the time; returns the milliseconds until the display must change. */
static uint32_t show(page_t *p)
{
    char t[48];
    mc_datetime_t now;
    uint32_t wait = 60000;
    if (mc_gate_time_local(p->app, &now) == MC_OK) {
        if (p->with_seconds) {
            snprintf(t, sizeof(t), "%02d:%02d:%02d", now.hour, now.minute, now.second);
            wait = 1000;
        } else {
            snprintf(t, sizeof(t), "%02d:%02d", now.hour, now.minute);
            wait = (uint32_t)(60 - now.second) * 1000u;
        }
        mc_gate_ui_set_text(p->app, p->time, t);
        char dd[8], mo[8], yy[8];
        snprintf(dd, sizeof(dd), "%02d", now.day);
        snprintf(mo, sizeof(mo), "%02d", now.month);
        snprintf(yy, sizeof(yy), "%04d", now.year);
        mc_text_fmt(t, sizeof(t), T(DATE), mc_gate_text(s_app, &clock_app_texts, T_WEEKDAY_MON + now.weekday % 7), dd, mo, yy);
        mc_gate_ui_set_text(p->app, p->date, t);
    } else {
        mc_gate_ui_set_text(p->app, p->time, "--:--");
        mc_gate_ui_set_text(p->app, p->date, T(DATE_UNSET));
    }

    int64_t ms = 0;
    if (mc_gate_time_now_ms(p->app, &ms) == MC_OK) {
        long min = (long)(ms / 60000);
        char hh[24], mm[24];
        snprintf(hh, sizeof(hh), "%ld", min / 60);
        snprintf(mm, sizeof(mm), "%ld", min % 60);
        mc_text_fmt(t, sizeof(t), T(UPTIME), hh, mm);
        mc_gate_ui_set_text(p->app, p->uptime, t);
    }
    return wait;
}

mc_err_t app_clock_main(mc_app_t *app)
{
    s_app = app;
    page_t p = {.app = app};
    mc_err_t err;
    mc_ui_id_t card;
    if ((err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &card)) != MC_OK) {
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    if ((err = mc_gate_ui_add(app, card, MC_UI_BIG, "", &p.time)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_DIVIDER, "", &p.date)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_TEXT, "", &p.uptime)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_SWITCH, T(SECONDS), &p.seconds)) != MC_OK) {
        return err;
    }
    char chips[64] = "";
    for (size_t i = 0; i < TIMERS_N; i++) {
        snprintf(chips + strlen(chips), sizeof(chips) - strlen(chips), "%s%s", i ? "|" : "", TIMERS[i].text);
    }
    if ((err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &card)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_HEADING, T(TIMER), NULL)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_TEXT, "", &p.timer_text)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_CHIPS, chips, &p.timer_chips)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_BUTTON, T(TIMER_STOP), &p.timer_stop)) != MC_OK ||
        (err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &card)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_HEADING, T(ALARM), NULL)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_LIST, NULL, &p.alarm_list)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_INPUT, T(ALARM_INPUT), &p.alarm_input)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_TEXT, "", &p.alarm_text)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_BUTTON, T(ALARM_CLEAN), &p.alarm_clean)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(app, p.seconds, MC_ICON_CLOCK);
    show_timer(&p);
    show_alarms(&p);

    for (;;) {
        uint32_t wait = show(&p);
        uint32_t left = 0;
        if (mc_gate_timer_left(app, &left) == MC_OK && left && left * 1000u + 500u < wait) {
            wait = left * 1000u + 500u; /* show "Kein Timer" when it rang */
        }
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, wait);
        if (err == MC_ERR_TIMEOUT) {
            show_timer(&p);
            continue;
        }
        if (err != MC_OK) {
            return err;
        }
        if (ev.kind == MC_UI_EV_QUIT) {
            return MC_OK;
        }
        if (ev.kind == MC_UI_EV_CHANGE && ev.id == p.seconds) {
            p.with_seconds = ev.value != 0;
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p.alarm_input) {
            char text[MC_UI_INPUT_BUF];
            if (mc_gate_ui_get_text(app, p.alarm_input, text, sizeof(text)) == MC_OK) {
                add_alarm(&p, text);
                mc_gate_ui_set_text(app, p.alarm_input, "");
            }
        } else if (ev.kind == MC_UI_EV_CLICK && ev.id == p.timer_stop) {
            mc_gate_timer_stop(app);
            show_timer(&p);
        } else if (ev.kind == MC_UI_EV_CLICK && ev.id == p.alarm_clean) {
            for (int i = 0; i < MC_GATE_ALARM_MAX; i++) {
                mc_gate_alarm_t a;
                if (mc_gate_alarm_get(app, i, &a) == MC_OK && a.used && !a.on) {
                    a.used = false;
                    mc_gate_alarm_set(app, i, &a);
                }
            }
            show_alarms(&p);
        } else if (ev.kind == MC_UI_EV_CLICK && ev.id == p.timer_chips) {
            if ((size_t)ev.value < TIMERS_N) {
                mc_gate_timer_start(app, TIMERS[ev.value].s);
                show_timer(&p);
            }
        } else if (ev.kind == MC_UI_EV_CLICK) {
            for (int i = 0; i < p.alarm_n; i++) {
                mc_gate_alarm_t a;
                if (ev.id == p.alarm_items[i] && mc_gate_alarm_get(app, p.alarm_index[i], &a) == MC_OK) {
                    a.on = !a.on;
                    mc_gate_alarm_set(app, p.alarm_index[i], &a);
                    show_alarms(&p);
                    break;
                }
            }
        } else if (ev.kind == MC_UI_EV_FOREGROUND) {
            show_timer(&p);
            show_alarms(&p);
        }
    }
}
