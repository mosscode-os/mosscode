/* Clock: large time, date and uptime, a countdown timer and alarms (on
 * chosen weekdays or once; a tap on an alarm opens its editor).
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
    .version = "0.3.0",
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
    mc_ui_id_t alarm_card;
    /* list of alarms (edit < 0) */
    mc_ui_id_t alarm_list, alarm_items[MC_GATE_ALARM_MAX], alarm_input, alarm_clean, alarm_text;
    int alarm_index[MC_GATE_ALARM_MAX];
    int alarm_n;
    /* editor of alarm `edit` */
    int edit;
    mc_ui_id_t e_time, e_on, e_days, e_day_chips, e_presets, e_input, e_delete, e_done;
    bool with_seconds;
} page_t;

/* Choices of edit.presets: daily, Monday to Friday, weekend, once. */
static const uint8_t PRESETS[] = {MC_GATE_ALARM_DAILY, 0x1F, 0x60, MC_GATE_ALARM_ONCE};
#define PRESETS_N (sizeof(PRESETS) / sizeof(PRESETS[0]))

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

/* "täglich", "Mo–Fr", "Sa und So", "einmalig" or "Mo, Mi, Fr". */
static void days_text(uint8_t days, char *out, size_t size)
{
    days &= MC_GATE_ALARM_DAILY;
    if (days == MC_GATE_ALARM_DAILY) {
        mc_text_copy(out, size, T(DAYS_DAILY));
    } else if (days == 0x1F) {
        mc_text_copy(out, size, T(DAYS_WEEKDAYS));
    } else if (days == 0x60) {
        mc_text_copy(out, size, T(DAYS_WEEKEND));
    } else if (days == MC_GATE_ALARM_ONCE) {
        mc_text_copy(out, size, T(DAYS_ONCE));
    } else {
        out[0] = '\0';
        for (int d = 0; d < 7; d++) {
            if (days & (1 << d)) {
                size_t n = strlen(out);
                snprintf(out + n, size - n, "%s%s", n ? ", " : "", mc_gate_text(s_app, &clock_app_texts, T_DAY_MON + d));
            }
        }
    }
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
        char t[96], days[48];
        char hh[8], mm[8];
        snprintf(hh, sizeof(hh), "%d", a.hour);
        snprintf(mm, sizeof(mm), "%02d", a.minute);
        days_text(a.days, days, sizeof(days));
        mc_text_fmt(t, sizeof(t), T(ALARM_ROW), hh, mm, days, a.on ? T(ALARM_ON) : T(ALARM_OFF));
        p->alarm_index[p->alarm_n] = i;
        mc_ui_id_t id = 0;
        mc_gate_ui_add(p->app, p->alarm_list, MC_UI_LIST_ITEM, t, &id);
        mc_gate_ui_set_icon(p->app, id, a.on ? MC_ICON_BELL : MC_ICON_MOON);
        p->alarm_items[p->alarm_n++] = id;
    }
    mc_gate_ui_set_text(p->app, p->alarm_text, p->alarm_n ? T(ALARM_TAP) : T(ALARM_NONE));
}

/* The list of alarms with the input for a new one, below the heading. */
static mc_err_t build_list(page_t *p)
{
    mc_err_t err;
    p->edit = -1;
    p->alarm_n = 0;
    if ((err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_LIST, NULL, &p->alarm_list)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_INPUT, T(ALARM_INPUT), &p->alarm_input)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_TEXT, "", &p->alarm_text)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_BUTTON, T(ALARM_CLEAN), &p->alarm_clean)) != MC_OK) {
        return err;
    }
    show_alarms(p);
    return MC_OK;
}

static void show_edit(page_t *p)
{
    mc_gate_alarm_t a;
    if (mc_gate_alarm_get(p->app, p->edit, &a) != MC_OK || !a.used) {
        return;
    }
    char t[64], days[48];
    snprintf(t, sizeof(t), "%d:%02d", a.hour, a.minute);
    mc_gate_ui_set_text(p->app, p->e_time, t);
    mc_gate_ui_set_value(p->app, p->e_on, a.on);
    days_text(a.days, days, sizeof(days));
    mc_text_fmt(t, sizeof(t), T(EDIT_DAYS), days);
    mc_gate_ui_set_text(p->app, p->e_days, t);
    /* Day chips: a check mark on the chosen days. */
    char chips[96] = "";
    for (int d = 0; d < 7; d++) {
        size_t n = strlen(chips);
        snprintf(chips + n, sizeof(chips) - n, "%s%s%s", d ? "|" : "", (a.days & (1 << d)) ? MC_ICON_CHECK " " : "",
                 mc_gate_text(s_app, &clock_app_texts, T_DAY_MON + d));
    }
    mc_gate_ui_set_text(p->app, p->e_day_chips, chips);
}

/* Replaces the list by the editor of alarm @p index. */
static mc_err_t open_edit(page_t *p, int index)
{
    mc_gate_ui_remove(p->app, p->alarm_list);
    mc_gate_ui_remove(p->app, p->alarm_input);
    mc_gate_ui_remove(p->app, p->alarm_text);
    mc_gate_ui_remove(p->app, p->alarm_clean);
    p->alarm_n = 0;
    p->edit = index;
    mc_err_t err;
    if ((err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_BIG, "", &p->e_time)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_SWITCH, T(EDIT_ON), &p->e_on)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_TEXT, "", &p->e_days)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_CHIPS, "", &p->e_day_chips)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_CHIPS, T(EDIT_PRESETS), &p->e_presets)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_INPUT, T(EDIT_TIME), &p->e_input)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_BUTTON, T(EDIT_DELETE), &p->e_delete)) != MC_OK ||
        (err = mc_gate_ui_add(p->app, p->alarm_card, MC_UI_BUTTON, T(EDIT_DONE), &p->e_done)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(p->app, p->e_on, MC_ICON_BELL);
    mc_gate_ui_set_icon(p->app, p->e_delete, MC_ICON_TRASH);
    show_edit(p);
    return MC_OK;
}

/* Back from the editor to the list. */
static mc_err_t close_edit(page_t *p)
{
    mc_ui_id_t ids[] = {p->e_time, p->e_on, p->e_days, p->e_day_chips, p->e_presets, p->e_input, p->e_delete, p->e_done};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        mc_gate_ui_remove(p->app, ids[i]);
    }
    return build_list(p);
}

/* Events of the editor; MC_ERR_* only when the page cannot be built. */
static mc_err_t edit_event(page_t *p, const mc_ui_event_t *ev)
{
    mc_gate_alarm_t a;
    if (mc_gate_alarm_get(p->app, p->edit, &a) != MC_OK || !a.used) {
        return close_edit(p);
    }
    if (ev->kind == MC_UI_EV_CLICK && ev->id == p->e_done) {
        return close_edit(p);
    }
    if (ev->kind == MC_UI_EV_CLICK && ev->id == p->e_delete) {
        a.used = false;
        mc_gate_alarm_set(p->app, p->edit, &a);
        return close_edit(p);
    }
    if (ev->kind == MC_UI_EV_CHANGE && ev->id == p->e_on) {
        a.on = ev->value != 0;
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->e_day_chips && ev->value >= 0 && ev->value < 7) {
        a.days ^= (uint8_t)(1 << ev->value);
        a.on = true;
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->e_presets && (size_t)ev->value < PRESETS_N) {
        a.days = PRESETS[ev->value];
        a.on = true;
    } else if (ev->kind == MC_UI_EV_CHANGE && ev->id == p->e_input) {
        char text[MC_UI_INPUT_BUF];
        int h, m;
        if (mc_gate_ui_get_text(p->app, p->e_input, text, sizeof(text)) != MC_OK) {
            return MC_OK;
        }
        mc_gate_ui_set_text(p->app, p->e_input, "");
        if (!parse_time(text, &h, &m)) {
            mc_gate_ui_set_text(p->app, p->e_days, T(ALARM_INVALID));
            return MC_OK;
        }
        a.hour = (uint8_t)h;
        a.minute = (uint8_t)m;
        a.on = true;
    } else {
        return MC_OK;
    }
    mc_gate_alarm_set(p->app, p->edit, &a);
    show_edit(p);
    return MC_OK;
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
        (err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &p.alarm_card)) != MC_OK ||
        (err = mc_gate_ui_add(app, p.alarm_card, MC_UI_HEADING, T(ALARM), NULL)) != MC_OK ||
        (err = build_list(&p)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(app, p.seconds, MC_ICON_CLOCK);
    show_timer(&p);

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
        if (p.edit >= 0 && ev.kind != MC_UI_EV_FOREGROUND && ev.id != p.seconds && ev.id != p.timer_chips &&
            ev.id != p.timer_stop) {
            if ((err = edit_event(&p, &ev)) != MC_OK) {
                return err;
            }
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p.seconds) {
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
                if (ev.id == p.alarm_items[i]) {
                    if ((err = open_edit(&p, p.alarm_index[i])) != MC_OK) {
                        return err;
                    }
                    break;
                }
            }
        } else if (ev.kind == MC_UI_EV_FOREGROUND) {
            show_timer(&p);
            if (p.edit >= 0) {
                show_edit(&p); /* a once alarm may have switched itself off */
            } else {
                show_alarms(&p);
            }
        }
    }
}
