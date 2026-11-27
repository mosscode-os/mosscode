/* Clock: large time, date and uptime. Updates once a minute, or every
 * second when "Sekunden anzeigen" is on (shows the refresh planner at work). */
#include <stdio.h>

#include "app_clock.h"

const mc_app_manifest_t app_clock_manifest = {
    .id = "os.mosscode.clock",
    .name = "Uhr",
    .version = "0.1.0",
    .caps = 0,
    .psram_kib = 0,
    .stack_kib = 4,
    .icon = MC_ICON_BELL,
};

static const char *const WEEKDAYS[7] = {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"};

typedef struct {
    mc_app_t *app;
    mc_ui_id_t time, date, uptime, seconds;
    bool with_seconds;
} page_t;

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
        snprintf(t, sizeof(t), "%s, %02d.%02d.%04d", WEEKDAYS[now.weekday % 7], now.day, now.month, now.year);
        mc_gate_ui_set_text(p->app, p->date, t);
    } else {
        mc_gate_ui_set_text(p->app, p->time, "--:--");
        mc_gate_ui_set_text(p->app, p->date, "Uhrzeit nicht gestellt");
    }

    int64_t ms = 0;
    if (mc_gate_time_now_ms(p->app, &ms) == MC_OK) {
        long min = (long)(ms / 60000);
        snprintf(t, sizeof(t), "Seit dem Start: %ld h %ld min", min / 60, min % 60);
        mc_gate_ui_set_text(p->app, p->uptime, t);
    }
    return wait;
}

mc_err_t app_clock_main(mc_app_t *app)
{
    page_t p = {.app = app};
    mc_err_t err;
    if ((err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_BIG, "", &p.time)) != MC_OK) {
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    if ((err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_HEADING, "", &p.date)) != MC_OK ||
        (err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &p.uptime)) != MC_OK ||
        (err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_SWITCH, "Sekunden anzeigen", &p.seconds)) != MC_OK) {
        return err;
    }

    for (;;) {
        uint32_t wait = show(&p);
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, wait);
        if (err == MC_ERR_TIMEOUT) {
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
        }
    }
}
