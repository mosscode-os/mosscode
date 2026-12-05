/* Settings: language, display (frontlight, refresh), energy, radio, apps
 * (developer mode), system information, each in a card. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_settings.h"
#include "settings_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &settings_texts, T_##id)

const mc_app_manifest_t app_settings_manifest = {
    .id = "os.mosscode.settings",
    .name = "Einstellungen",
    .version = "0.4.0",
    .caps = MC_CAP_FRONTLIGHT | MC_CAP_EPD_REFRESH | MC_CAP_SYSTEM,
    .psram_kib = 4,
    .stack_kib = 8, /* switching the developer mode checks the apps on the card */
    .icon = MC_ICON_SETTINGS,
    .texts = &settings_texts,
    .name_text = T_TITLE,
};

enum { INFO_INTERVAL_MS = 30000 };

/* Standby choices: seconds and their text (NULL: "never"). */
static const struct {
    uint32_t s;
    const char *text;
} IDLE[] = {{60, "1 min"}, {120, "2 min"}, {300, "5 min"}, {900, "15 min"}, {0, NULL}};
#define IDLE_N (sizeof(IDLE) / sizeof(IDLE[0]))

/* Radio presets that the MeshCore sources name (platformio.ini, docs/radio_presets.md);
 * everything else through "own values". The coding rate only affects sending. */
static const struct {
    unsigned text;
    uint32_t freq_khz;
    uint16_t bw_x10;
    uint8_t sf, cr;
} PRESET[] = {
    {T_PRESET_EU, 869618, 625, 8, 5},
    {T_PRESET_PT, 869618, 625, 7, 6},
};
#define PRESET_N (sizeof(PRESET) / sizeof(PRESET[0]))

static const int8_t POWER[] = {22, 17, 14, 10};
#define POWER_N (sizeof(POWER) / sizeof(POWER[0]))

#define LANGS_MAX 10
#define KBDS_MAX 10
#define ROOTS_MAX 16
#define NETS_MAX 8

typedef struct {
    mc_app_t *app;
    mc_ui_id_t light_on, level_text, level, refresh, refresh_mode, crisp, devmode, version, uptime, apps, notes;
    mc_ui_id_t idle, sleep, off, battery;
    mc_ui_id_t time_text, time_input, time_hint;
    mc_ui_id_t roots[ROOTS_MAX]; /* top-level widgets of the shown page */
    uint32_t n_roots;
    bool net_page;               /* the page "WLAN and updates" is shown */
    mc_ui_id_t net_item;         /* main page: opens it */
    mc_ui_id_t net_switch, net_status, net_scan, net_list, net_items[NETS_MAX], net_pass, net_hint, net_forget, net_back;
    mc_ui_id_t ota_text, ota_list, ota_check, ota_install, ota_restart;
    mc_gate_net_ap_t aps[NETS_MAX];
    uint32_t n_aps;
    int chosen;                  /* index in aps waiting for its password, -1 = none */
    mc_ui_id_t radio_text, radio_stats, preset_items[PRESET_N], radio_input, radio_hint, power;
    mc_ui_id_t lang_items[LANGS_MAX];
    mc_gate_lang_t langs[LANGS_MAX];
    mc_ui_id_t kbd_items[KBDS_MAX], kbd_hint;
    mc_gate_kbd_t kbds[KBDS_MAX];
    uint32_t kbd_count;
    uint32_t lang_count;
    bool on;
    int brightness;
} page_t;

static void num(char *buf, size_t size, long v)
{
    snprintf(buf, size, "%ld", v);
}

/* "3,85" or "3.85": @p whole and two decimals with the language's separator. */
static void decimal(char *buf, size_t size, unsigned whole, unsigned frac, const char *digits)
{
    snprintf(buf, size, digits, whole, T(DECIMAL), frac);
}

static void show_level(page_t *p)
{
    char t[40], n[12];
    num(n, sizeof(n), p->brightness);
    mc_text_fmt(t, sizeof(t), T(BRIGHTNESS), n);
    mc_gate_ui_set_text(p->app, p->level_text, t);
}

/* The active language gets a check mark. */
/* Active layouts get a check mark; the list is read again (a switch elsewhere). */
static void show_kbd(page_t *p)
{
    for (uint32_t i = 0; i < p->kbd_count; i++) {
        mc_gate_kbd_info(p->app, i, &p->kbds[i]);
        mc_gate_ui_set_icon(p->app, p->kbd_items[i], p->kbds[i].active ? MC_ICON_CHECK : NULL);
    }
}

static void show_lang(page_t *p)
{
    char code[MC_GATE_LANG_CODE_MAX] = "";
    mc_gate_lang_get(p->app, code, sizeof(code));
    for (uint32_t i = 0; i < p->lang_count; i++) {
        mc_gate_ui_set_icon(p->app, p->lang_items[i], strcmp(p->langs[i].code, code) == 0 ? MC_ICON_CHECK : NULL);
    }
}

static void show_power(page_t *p)
{
    mc_power_info_t pi;
    if (mc_gate_power_info(p->app, &pi) != MC_OK) {
        return;
    }
    char t[80], pct[12], volts[16];
    for (size_t i = 0; i < IDLE_N; i++) {
        if (IDLE[i].s == pi.idle_s) {
            mc_gate_ui_set_value(p->app, p->idle, (int32_t)i);
        }
    }
    if (pi.battery_percent < 0) {
        mc_text_copy(t, sizeof(t), T(BATTERY_UNKNOWN));
    } else {
        num(pct, sizeof(pct), pi.battery_percent);
        decimal(volts, sizeof(volts), (unsigned)(pi.battery_mv / 1000), (unsigned)(pi.battery_mv % 1000 / 10),
                "%u%s%02u");
        mc_text_fmt(t, sizeof(t), pi.charging == 1 ? T(BATTERY_CHARGING) : T(BATTERY), pct, volts);
    }
    mc_gate_ui_set_text(p->app, p->battery, t);
}

/* "869,618 MHz" (or with a point), without trailing zeros. */
static void format_mhz(char *buf, size_t size, uint32_t khz)
{
    unsigned frac = (unsigned)(khz % 1000);
    if (frac == 0) {
        snprintf(buf, size, "%u MHz", (unsigned)(khz / 1000));
    } else {
        char f[4];
        snprintf(f, sizeof(f), "%03u", frac);
        for (int i = 2; i > 0 && f[i] == '0'; i--) {
            f[i] = '\0';
        }
        snprintf(buf, size, "%u%s%s MHz", (unsigned)(khz / 1000), T(DECIMAL), f);
    }
}

static void show_radio(page_t *p)
{
    mc_gate_radio_t r;
    if (mc_gate_radio_get(p->app, &r) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->radio_text, T(RADIO_NONE));
        return;
    }
    char mhz[24], bw[16], sf[8], dbm[8], a[12], b[12], c[12], d[12], t[128];
    format_mhz(mhz, sizeof(mhz), r.freq_khz);
    const char *preset = T(RADIO_OWN);
    for (size_t i = 0; i < PRESET_N; i++) {
        if (PRESET[i].freq_khz == r.freq_khz && PRESET[i].bw_x10 == r.bw_x10 && PRESET[i].sf == r.sf) {
            preset = mc_gate_text(p->app, &settings_texts, PRESET[i].text);
        }
    }
    decimal(bw, sizeof(bw), r.bw_x10 / 10u, r.bw_x10 % 10u, "%u%s%u");
    num(sf, sizeof(sf), r.sf);
    num(dbm, sizeof(dbm), r.tx_dbm);
    mc_text_fmt(t, sizeof(t), T(RADIO_SUMMARY), mhz, bw, sf, dbm, preset);
    mc_gate_ui_set_text(p->app, p->radio_text, t);
    for (size_t i = 0; i < POWER_N; i++) {
        if (POWER[i] == r.tx_dbm) {
            mc_gate_ui_set_value(p->app, p->power, (int32_t)i);
        }
    }
    num(a, sizeof(a), (long)r.rx);
    num(b, sizeof(b), (long)r.tx);
    num(c, sizeof(c), r.last_rssi);
    num(d, sizeof(d), r.last_snr);
    if (!r.ready) {
        mc_text_copy(t, sizeof(t), T(RADIO_NOT_READY));
    } else if (r.rx) {
        mc_text_fmt(t, sizeof(t), T(RADIO_STATS), a, b, c, d);
    } else {
        mc_text_fmt(t, sizeof(t), T(RADIO_STATS_NONE), b);
    }
    mc_gate_ui_set_text(p->app, p->radio_stats, t);
    if (r.managed) {
        mc_gate_ui_set_text(p->app, p->radio_hint, T(RADIO_MANAGED));
    }
}

static void set_radio(page_t *p, const mc_gate_radio_t *r)
{
    mc_err_t err = mc_gate_radio_set(p->app, r);
    mc_gate_ui_set_text(p->app, p->radio_hint, err == MC_OK ? T(RADIO_APPLIED) : T(RADIO_INVALID));
    show_radio(p); /* says so if Meshtastic sets the radio */
}

/* "MHz kHz SF", e.g. "869,525 250 11" (comma or point). */
static void radio_own_values(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->radio_input, t, sizeof(t)) != MC_OK || !t[0]) {
        return;
    }
    for (char *c = t; *c; c++) {
        if (*c == ',') {
            *c = '.';
        }
    }
    char *end;
    double mhz = strtod(t, &end);
    double khz = strtod(end, &end);
    long sf = strtol(end, &end, 10);
    mc_gate_radio_t r;
    mc_gate_radio_get(p->app, &r);
    if (mhz < 150 || mhz > 960 || khz < 7.8 || khz > 500 || sf < 7 || sf > 12) {
        mc_gate_ui_set_text(p->app, p->radio_hint, T(RADIO_FORMAT));
        return;
    }
    r.freq_khz = (uint32_t)(mhz * 1000.0 + 0.5);
    r.bw_x10 = (uint16_t)(khz * 10.0 + 0.5);
    r.sf = (uint8_t)sf;
    set_radio(p, &r);
}

static void show_time(page_t *p)
{
    mc_datetime_t now;
    char t[96], d[8], m[8], y[8], hm[16];
    if (mc_gate_time_local(p->app, &now) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->time_text, T(TIME_UNSET));
        return;
    }
    snprintf(d, sizeof(d), "%02d", now.day);
    snprintf(m, sizeof(m), "%02d", now.month);
    snprintf(y, sizeof(y), "%d", now.year);
    snprintf(hm, sizeof(hm), "%02d:%02d", now.hour, now.minute);
    mc_text_fmt(t, sizeof(t), T(TIME_NOW), d, m, y, hm);
    mc_gate_ui_set_text(p->app, p->time_text, t);
}

/* "24.12.2026 18:30", "2026-12-24 18:30" or only "18:30" (keeps the date). */
static void set_time(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->time_input, t, sizeof(t)) != MC_OK || !t[0]) {
        return;
    }
    long v[6];
    int n = 0;
    for (const char *c = t; *c && n < 6;) {
        if (*c >= '0' && *c <= '9') {
            char *end;
            v[n++] = strtol(c, &end, 10);
            c = end;
        } else {
            c++;
        }
    }
    mc_datetime_t dt = {0};
    bool ok = true;
    if (n == 2 || n == 3) { /* time only */
        ok = mc_gate_time_local(p->app, &dt) == MC_OK;
        dt.hour = (int8_t)v[0];
        dt.minute = (int8_t)v[1];
        dt.second = (int8_t)(n == 3 ? v[2] : 0);
    } else if (n >= 5) {
        bool iso = v[0] > 31; /* year first */
        dt.year = (int16_t)(iso ? v[0] : v[2]);
        dt.month = (int8_t)v[1];
        dt.day = (int8_t)(iso ? v[2] : v[0]);
        dt.hour = (int8_t)v[3];
        dt.minute = (int8_t)v[4];
        dt.second = (int8_t)(n == 6 ? v[5] : 0);
        ok = v[0] < 10000 && v[1] < 100 && v[2] < 10000 && v[3] < 100 && v[4] < 100;
    } else {
        ok = false;
    }
    mc_err_t err = ok ? mc_gate_time_set(p->app, &dt) : MC_ERR_INVALID_ARG;
    mc_gate_ui_set_text(p->app, p->time_hint, err == MC_OK                 ? T(TIME_DONE)
                                              : !ok && (n == 2 || n == 3) ? T(TIME_NEED_DATE)
                                                                          : T(TIME_INVALID));
    if (err == MC_OK) {
        mc_gate_ui_set_text(p->app, p->time_input, "");
    }
    show_time(p);
}

static void show_info(page_t *p)
{
    mc_sysinfo_t si;
    if (mc_gate_sysinfo(p->app, &si) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->version, T(INFO_NONE));
        return;
    }
    char t[80], a[24], b[24];
    snprintf(a, sizeof(a), "%u.%u", si.abi_major, si.abi_minor);
    mc_text_fmt(t, sizeof(t), T(INFO_VERSION), si.os_version, a);
    mc_gate_ui_set_text(p->app, p->version, t);
    num(a, sizeof(a), (long)(si.uptime_s / 3600));
    num(b, sizeof(b), (long)(si.uptime_s / 60 % 60));
    mc_text_fmt(t, sizeof(t), T(INFO_UPTIME), a, b);
    mc_gate_ui_set_text(p->app, p->uptime, t);
    num(a, sizeof(a), (long)si.apps_registered);
    num(b, sizeof(b), (long)si.apps_running);
    mc_text_fmt(t, sizeof(t), T(INFO_APPS), a, b);
    mc_gate_ui_set_text(p->app, p->apps, t);
    num(a, sizeof(a), (long)si.notifications);
    mc_text_fmt(t, sizeof(t), T(INFO_NOTIFICATIONS), a);
    mc_gate_ui_set_text(p->app, p->notes, t);
    show_power(p);
    show_radio(p);
    show_time(p);
}

static void root(page_t *p, mc_ui_id_t id)
{
    if (id && p->n_roots < ROOTS_MAX) {
        p->roots[p->n_roots++] = id;
    }
}

static void clear_page(page_t *p)
{
    for (uint32_t i = 0; i < p->n_roots; i++) {
        mc_gate_ui_remove(p->app, p->roots[i]);
    }
    p->n_roots = 0;
}

static mc_err_t build(page_t *p)
{
    mc_app_t *a = p->app;
    mc_err_t err;
    mc_ui_id_t card = MC_UI_ROOT, list;
#define ADD(kind, text, out)                                          \
    do {                                                              \
        if ((err = mc_gate_ui_add(a, card, kind, text, out)) != MC_OK) \
            return err;                                               \
    } while (0)
#define CARD()                                                                          \
    do {                                                                                \
        if ((err = mc_gate_ui_add(a, MC_UI_ROOT, MC_UI_CARD, NULL, &card)) != MC_OK)    \
            return err;                                                                 \
        root(p, card);                                                                  \
    } while (0)
    mc_ui_id_t heading = 0;
    ADD(MC_UI_HEADING, T(TITLE), &heading);
    root(p, heading);

    CARD(); /* language */
    ADD(MC_UI_TEXT, T(LANG), NULL);
    ADD(MC_UI_LIST, NULL, &list);
    p->lang_count = 0;
    while (p->lang_count < LANGS_MAX && mc_gate_lang_info(a, p->lang_count, &p->langs[p->lang_count]) == MC_OK) {
        if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, p->langs[p->lang_count].name,
                                  &p->lang_items[p->lang_count])) != MC_OK) {
            return err;
        }
        p->lang_count++;
    }
    ADD(MC_UI_TEXT, T(LANG_HINT), NULL);

    CARD(); /* keyboard */
    ADD(MC_UI_TEXT, T(KBD), NULL);
    ADD(MC_UI_LIST, NULL, &list);
    p->kbd_count = 0;
    while (p->kbd_count < KBDS_MAX && mc_gate_kbd_info(a, p->kbd_count, &p->kbds[p->kbd_count]) == MC_OK) {
        if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, p->kbds[p->kbd_count].name,
                                  &p->kbd_items[p->kbd_count])) != MC_OK) {
            return err;
        }
        p->kbd_count++;
    }
    ADD(MC_UI_TEXT, T(KBD_HINT), &p->kbd_hint);

    CARD(); /* WLAN and OS updates: a page of their own */
    ADD(MC_UI_LIST, NULL, &list);
    if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, T(NET_ITEM), &p->net_item)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(a, p->net_item, MC_ICON_WIFI);

    CARD(); /* date and time */
    ADD(MC_UI_TEXT, T(TIME), NULL);
    ADD(MC_UI_TEXT, "", &p->time_text);
    ADD(MC_UI_INPUT, T(TIME_INPUT), &p->time_input);
    ADD(MC_UI_TEXT, T(TIME_HINT), &p->time_hint);

    CARD(); /* display */
    ADD(MC_UI_SWITCH, T(LIGHT), &p->light_on);
    mc_gate_ui_set_icon(a, p->light_on, MC_ICON_LIGHT);
    ADD(MC_UI_TEXT, "", &p->level_text);
    ADD(MC_UI_SLIDER, NULL, &p->level);
    ADD(MC_UI_LIST, NULL, &list);
    if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, T(REFRESH), &p->refresh)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(a, p->refresh, MC_ICON_REFRESH);
    mc_gate_display_t di;
    if (mc_gate_display_info(a, &di) == MC_OK) { /* only with a panel */
        ADD(MC_UI_TEXT, T(REFRESH_MODE), NULL);
        char modes[96];
        snprintf(modes, sizeof(modes), "%s|%s|%s", T(MODE_WINDOW), T(MODE_FRAME), T(MODE_FULL));
        ADD(MC_UI_CHOICE, modes, &p->refresh_mode);
        mc_gate_ui_set_value(a, p->refresh_mode, (int32_t)di.mode);
        ADD(MC_UI_TEXT, T(REFRESH_MODE_HINT), NULL);
        ADD(MC_UI_SWITCH, T(CRISP), &p->crisp);
        mc_gate_ui_set_value(a, p->crisp, di.crisp != 0);
        ADD(MC_UI_TEXT, T(CRISP_HINT), NULL);
    }

    CARD(); /* energy */
    ADD(MC_UI_TEXT, T(IDLE), NULL);
    char choice[96] = "";
    for (size_t i = 0; i < IDLE_N; i++) {
        snprintf(choice + strlen(choice), sizeof(choice) - strlen(choice), "%s%s", i ? "|" : "",
                 IDLE[i].text ? IDLE[i].text : T(IDLE_NEVER));
    }
    ADD(MC_UI_CHOICE, choice, &p->idle);
    ADD(MC_UI_LIST, NULL, &list);
    if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, T(SLEEP), &p->sleep)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(a, p->sleep, MC_ICON_MOON);
    if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, T(OFF), &p->off)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(a, p->off, MC_ICON_LIGHT);
    ADD(MC_UI_TEXT, "", &p->battery);

    CARD(); /* radio */
    ADD(MC_UI_TEXT, "", &p->radio_text);
    ADD(MC_UI_TEXT, "", &p->radio_stats);
    ADD(MC_UI_LIST, NULL, &list);
    for (size_t i = 0; i < PRESET_N; i++) {
        if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, mc_gate_text(a, &settings_texts, PRESET[i].text),
                                  &p->preset_items[i])) != MC_OK) {
            return err;
        }
        mc_gate_ui_set_icon(a, p->preset_items[i], MC_ICON_TOWER);
    }
    ADD(MC_UI_INPUT, T(RADIO_INPUT), &p->radio_input);
    ADD(MC_UI_TEXT, T(RADIO_HINT), &p->radio_hint);
    ADD(MC_UI_TEXT, T(RADIO_POWER), NULL);
    choice[0] = '\0';
    for (size_t i = 0; i < POWER_N; i++) {
        snprintf(choice + strlen(choice), sizeof(choice) - strlen(choice), "%s%d dBm", i ? "|" : "", POWER[i]);
    }
    ADD(MC_UI_CHOICE, choice, &p->power);

    CARD(); /* apps */
    ADD(MC_UI_SWITCH, T(DEVMODE), &p->devmode);
    mc_gate_ui_set_icon(a, p->devmode, MC_ICON_LOCK);
    ADD(MC_UI_TEXT, T(DEVMODE_HINT), NULL);

    CARD(); /* about */
    ADD(MC_UI_TEXT, "", &p->version);
    ADD(MC_UI_TEXT, "", &p->uptime);
    ADD(MC_UI_TEXT, "", &p->apps);
    ADD(MC_UI_TEXT, "", &p->notes);
#undef ADD
#undef CARD
    return MC_OK;
}

/* ---- page "WLAN and updates" --------------------------------------------- */

static void show_net(page_t *p)
{
    mc_gate_net_t n;
    char t[96], dbm[8];
    if (mc_gate_net_info(p->app, &n) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->net_status, T(NET_NONE));
        return;
    }
    mc_gate_ui_set_value(p->app, p->net_switch, n.enabled);
    snprintf(dbm, sizeof(dbm), "%d", n.rssi);
    switch (n.state) {
    case MC_GATE_NET_CONNECTED: mc_text_fmt(t, sizeof(t), T(NET_CONNECTED), n.ssid, n.ip, dbm); break;
    case MC_GATE_NET_CONNECTING: mc_text_fmt(t, sizeof(t), T(NET_CONNECTING), n.ssid); break;
    case MC_GATE_NET_FAILED: mc_text_fmt(t, sizeof(t), T(NET_FAILED), n.ssid); break;
    case MC_GATE_NET_OFF: mc_text_copy(t, sizeof(t), T(NET_OFF)); break;
    default: mc_text_copy(t, sizeof(t), n.ssid[0] ? T(NET_NOT_IN_RANGE) : T(NET_NOT_SET)); break;
    }
    mc_gate_ui_set_text(p->app, p->net_status, t);
}

static void show_ota(page_t *p)
{
    mc_gate_ota_t o;
    char t[128], mib[16];
    if (mc_gate_ota_info(p->app, &o) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->ota_text, T(OTA_NONE));
        return;
    }
    decimal(mib, sizeof(mib), o.size / (1024u * 1024u), o.size % (1024u * 1024u) * 10u / (1024u * 1024u), "%u%s%u");
    switch (o.state) {
    case MC_GATE_OTA_CHECKING: mc_text_copy(t, sizeof(t), T(OTA_CHECKING)); break;
    case MC_GATE_OTA_UP_TO_DATE: mc_text_fmt(t, sizeof(t), T(OTA_UP_TO_DATE), o.current); break;
    case MC_GATE_OTA_AVAILABLE: mc_text_fmt(t, sizeof(t), T(OTA_AVAILABLE), o.available, o.current, mib); break;
    case MC_GATE_OTA_DOWNLOADING: mc_text_fmt(t, sizeof(t), T(OTA_DOWNLOADING), o.available); break;
    case MC_GATE_OTA_READY: mc_text_fmt(t, sizeof(t), T(OTA_READY), o.available); break;
    case MC_GATE_OTA_FAILED:
        mc_text_copy(t, sizeof(t), o.error == MC_ERR_DENIED      ? T(OTA_DENIED)
                                   : o.error == MC_ERR_INVALID_STATE ? T(OTA_OFFLINE)
                                                                     : T(OTA_FAILED));
        break;
    default: mc_text_fmt(t, sizeof(t), T(OTA_CURRENT), o.current); break;
    }
    mc_gate_ui_set_text(p->app, p->ota_text, t);
    /* the next step as a row of its own, once it is possible */
    if (o.state == MC_GATE_OTA_AVAILABLE && !p->ota_install) {
        mc_gate_ui_add(p->app, p->ota_list, MC_UI_LIST_ITEM, T(OTA_INSTALL), &p->ota_install);
        mc_gate_ui_set_icon(p->app, p->ota_install, MC_ICON_DOWNLOAD);
    }
    if (o.state == MC_GATE_OTA_READY && !p->ota_restart) {
        mc_gate_ui_add(p->app, p->ota_list, MC_UI_LIST_ITEM, T(OTA_RESTART), &p->ota_restart);
        mc_gate_ui_set_icon(p->app, p->ota_restart, MC_ICON_REFRESH);
    }
}

static mc_err_t build_net(page_t *p)
{
    mc_app_t *a = p->app;
    mc_ui_id_t card, list, id = 0;
    mc_err_t err;
    memset(p->net_items, 0, sizeof(p->net_items));
    p->n_aps = 0;
    p->chosen = -1;
    p->ota_install = p->ota_restart = 0;
#define NADD(parent, kind, text, out)                                          \
    do {                                                                       \
        if ((err = mc_gate_ui_add(a, parent, kind, text, out)) != MC_OK)       \
            return err;                                                        \
    } while (0)
    NADD(MC_UI_ROOT, MC_UI_HEADING, T(NET_TITLE), &id);
    root(p, id);
    NADD(MC_UI_ROOT, MC_UI_CARD, NULL, &card); /* WLAN */
    root(p, card);
    NADD(card, MC_UI_SWITCH, T(NET_WLAN), &p->net_switch);
    mc_gate_ui_set_icon(a, p->net_switch, MC_ICON_WIFI);
    NADD(card, MC_UI_TEXT, "", &p->net_status);
    NADD(card, MC_UI_LIST, NULL, &list);
    NADD(list, MC_UI_LIST_ITEM, T(NET_SCAN), &p->net_scan);
    mc_gate_ui_set_icon(a, p->net_scan, MC_ICON_SEARCH);
    NADD(list, MC_UI_LIST_ITEM, T(NET_FORGET), &p->net_forget);
    NADD(card, MC_UI_INPUT, T(NET_PASSWORD), &p->net_pass);
    NADD(card, MC_UI_TEXT, T(NET_HINT), &p->net_hint);
    NADD(MC_UI_ROOT, MC_UI_CARD, NULL, &card); /* networks found (filled by a scan) */
    root(p, card);
    NADD(card, MC_UI_TEXT, T(NET_FOUND), NULL);
    NADD(card, MC_UI_LIST, NULL, &p->net_list);
    NADD(MC_UI_ROOT, MC_UI_CARD, NULL, &card); /* OS updates */
    root(p, card);
    NADD(card, MC_UI_TEXT, T(OTA_TITLE), NULL);
    NADD(card, MC_UI_TEXT, "", &p->ota_text);
    NADD(card, MC_UI_LIST, NULL, &p->ota_list);
    NADD(p->ota_list, MC_UI_LIST_ITEM, T(OTA_CHECK), &p->ota_check);
    mc_gate_ui_set_icon(a, p->ota_check, MC_ICON_REFRESH);
    NADD(MC_UI_ROOT, MC_UI_BUTTON, T(NET_BACK), &p->net_back);
    root(p, p->net_back);
#undef NADD
    show_net(p);
    show_ota(p);
    return MC_OK;
}

static void scan(page_t *p)
{
    mc_gate_ui_set_text(p->app, p->net_hint, T(NET_SCANNING));
    for (uint32_t i = 0; i < p->n_aps; i++) {
        mc_gate_ui_remove(p->app, p->net_items[i]);
        p->net_items[i] = 0;
    }
    p->n_aps = 0;
    p->chosen = -1;
    uint32_t n = 0;
    mc_err_t err = mc_gate_net_scan(p->app, p->aps, NETS_MAX, &n);
    for (uint32_t i = 0; err == MC_OK && i < n; i++) {
        char t[80], dbm[8];
        snprintf(dbm, sizeof(dbm), "%d", p->aps[i].rssi);
        mc_text_fmt(t, sizeof(t), p->aps[i].secure ? T(NET_AP_SECURE) : T(NET_AP_OPEN), p->aps[i].ssid, dbm);
        if (mc_gate_ui_add(p->app, p->net_list, MC_UI_LIST_ITEM, t, &p->net_items[i]) == MC_OK) {
            mc_gate_ui_set_icon(p->app, p->net_items[i], MC_ICON_WIFI);
            p->n_aps = i + 1;
        }
    }
    mc_gate_ui_set_text(p->app, p->net_hint, err != MC_OK ? T(NET_SCAN_FAILED) : n ? T(NET_CHOOSE) : T(NET_NOTHING));
    show_net(p);
}

static void choose(page_t *p, uint32_t i)
{
    char t[96];
    if (!p->aps[i].secure) {
        mc_gate_net_connect(p->app, p->aps[i].ssid, "");
        mc_text_fmt(t, sizeof(t), T(NET_JOINING), p->aps[i].ssid);
        mc_gate_ui_set_text(p->app, p->net_hint, t);
        show_net(p);
        return;
    }
    p->chosen = (int)i;
    mc_text_fmt(t, sizeof(t), T(NET_ENTER_PASSWORD), p->aps[i].ssid);
    mc_gate_ui_set_text(p->app, p->net_hint, t);
}

static void password_entered(page_t *p)
{
    char pass[MC_UI_INPUT_BUF], t[96];
    if (p->chosen < 0 || mc_gate_ui_get_text(p->app, p->net_pass, pass, sizeof(pass)) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->net_hint, T(NET_CHOOSE_FIRST));
        return;
    }
    const char *ssid = p->aps[p->chosen].ssid;
    mc_err_t err = mc_gate_net_connect(p->app, ssid, pass);
    mc_gate_ui_set_text(p->app, p->net_pass, "");
    if (err == MC_ERR_INVALID_ARG) {
        mc_gate_ui_set_text(p->app, p->net_hint, T(NET_PASSWORD_LENGTH));
        return;
    }
    mc_text_fmt(t, sizeof(t), T(NET_JOINING), ssid);
    mc_gate_ui_set_text(p->app, p->net_hint, err == MC_OK ? t : T(NET_SCAN_FAILED));
    p->chosen = -1;
    show_net(p);
}

/* Main page with its current values. */
static mc_err_t open_main(page_t *p)
{
    clear_page(p);
    p->net_page = false;
    mc_err_t err = build(p);
    if (err != MC_OK) {
        return err;
    }
    mc_gate_ui_set_value(p->app, p->light_on, p->on);
    mc_gate_ui_set_value(p->app, p->level, p->brightness);
    bool dev = false;
    mc_gate_devmode_get(p->app, &dev);
    mc_gate_ui_set_value(p->app, p->devmode, dev);
    show_level(p);
    show_lang(p);
    show_kbd(p);
    show_info(p);
    return MC_OK;
}

static mc_err_t open_net(page_t *p)
{
    clear_page(p);
    p->net_page = true;
    return build_net(p);
}

/* Events of the page "WLAN and updates"; false: not one of its widgets. */
static bool net_event(page_t *p, const mc_ui_event_t *ev)
{
    if (ev->kind == MC_UI_EV_CHANGE && ev->id == p->net_switch) {
        mc_gate_net_set_enabled(p->app, ev->value != 0);
        show_net(p);
    } else if (ev->kind == MC_UI_EV_CHANGE && ev->id == p->net_pass) {
        password_entered(p);
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->net_scan) {
        scan(p);
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->net_forget) {
        mc_gate_net_forget(p->app);
        mc_gate_ui_set_text(p->app, p->net_hint, T(NET_FORGOTTEN));
        show_net(p);
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->ota_check) {
        mc_gate_ui_set_text(p->app, p->ota_text, T(OTA_CHECKING));
        mc_gate_ota_check(p->app);
        show_ota(p);
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->ota_install && p->ota_install) {
        mc_gate_ui_set_text(p->app, p->ota_text, T(OTA_LOADING));
        mc_gate_ota_install(p->app); /* blocks for minutes */
        show_ota(p);
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->ota_restart && p->ota_restart) {
        if (mc_gate_ota_restart(p->app) != MC_OK) {
            mc_gate_ui_set_text(p->app, p->ota_text, T(OTA_NO_RESTART));
        }
    } else if (ev->kind == MC_UI_EV_CLICK && ev->id == p->net_back) {
        open_main(p);
    } else {
        for (uint32_t i = 0; i < p->n_aps; i++) {
            if (ev->kind == MC_UI_EV_CLICK && ev->id == p->net_items[i]) {
                choose(p, i);
                return true;
            }
        }
        return false;
    }
    return true;
}

mc_err_t app_settings_main(mc_app_t *app)
{
    s_app = app;
    page_t p = {.app = app, .brightness = 50, .chosen = -1};
    mc_gate_frontlight_get(app, &p.on, &p.brightness);

    mc_err_t err = open_main(&p);
    if (err != MC_OK) {
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err; /* nothing to do without a display */
    }
    bool off_asked = false;

    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, INFO_INTERVAL_MS);
        if (err == MC_ERR_TIMEOUT) {
            if (p.net_page) {
                show_net(&p);
            } else {
                show_info(&p);
            }
            continue;
        }
        if (err != MC_OK) {
            return err;
        }
        if (ev.kind == MC_UI_EV_QUIT) {
            return MC_OK;
        }
        if (p.net_page) {
            if (ev.kind == MC_UI_EV_FOREGROUND) {
                show_net(&p);
                show_ota(&p);
            } else {
                net_event(&p, &ev);
            }
            continue;
        }
        if (ev.kind == MC_UI_EV_CLICK && ev.id == p.net_item) {
            open_net(&p);
            continue;
        }
        switch (ev.kind) {
        case MC_UI_EV_QUIT:
            return MC_OK;
        case MC_UI_EV_FOREGROUND:
            show_kbd(&p); /* a language switch may have chosen another layout */
            show_info(&p);
            break;
        case MC_UI_EV_CHANGE:
            if (ev.id == p.radio_input) {
                radio_own_values(&p);
                break;
            }
            if (ev.id == p.time_input) {
                set_time(&p);
                break;
            }
            if (ev.id == p.devmode) {
                mc_gate_devmode_set(app, ev.value != 0);
                show_info(&p);
                break;
            }
            if (ev.id == p.idle) {
                if ((size_t)ev.value < IDLE_N) {
                    mc_gate_power_set_idle(app, IDLE[ev.value].s);
                }
                show_power(&p);
                break;
            }
            if (ev.id == p.crisp && p.crisp) {
                mc_gate_display_set_crisp(app, ev.value != 0);
                break;
            }
            if (ev.id == p.refresh_mode && p.refresh_mode) {
                mc_gate_display_set_mode(app, (uint32_t)ev.value);
                break;
            }
            if (ev.id == p.power) {
                mc_gate_radio_t r;
                if ((size_t)ev.value < POWER_N && mc_gate_radio_get(app, &r) == MC_OK) {
                    r.tx_dbm = POWER[ev.value];
                    set_radio(&p, &r);
                }
                break;
            }
            if (ev.id == p.light_on) {
                p.on = ev.value != 0;
            } else if (ev.id == p.level) {
                p.brightness = ev.value < 1 ? 1 : ev.value;
                show_level(&p);
            }
            mc_gate_frontlight_set(app, p.on, p.brightness);
            break;
        case MC_UI_EV_CLICK:
            if (ev.id == p.refresh) {
                mc_gate_display_full_refresh(app);
            } else if (ev.id == p.sleep) {
                mc_gate_power_sleep(app);
            } else if (ev.id == p.off && !off_asked) {
                off_asked = true; /* a second tap switches off */
                mc_gate_ui_set_text(app, p.off, T(OFF_ASK));
            } else if (ev.id == p.off) {
                off_asked = false;
                mc_err_t e = mc_gate_power_off(app); /* returns only if it stays on */
                mc_gate_ui_set_text(app, p.off, e == MC_ERR_INVALID_STATE ? T(OFF_USB) : T(OFF_UNSUPPORTED));
            }
            for (uint32_t i = 0; i < p.kbd_count; i++) {
                if (ev.id == p.kbd_items[i]) {
                    mc_err_t e = mc_gate_kbd_set_active(app, p.kbds[i].code, !p.kbds[i].active);
                    mc_gate_ui_set_text(app, p.kbd_hint, e == MC_ERR_INVALID_STATE ? T(KBD_LAST) : T(KBD_HINT));
                    show_kbd(&p);
                }
            }
            for (uint32_t i = 0; i < p.lang_count; i++) {
                if (ev.id == p.lang_items[i]) {
                    /* The shell then starts the apps again, this one too. */
                    mc_gate_lang_set(app, p.langs[i].code);
                    show_lang(&p);
                }
            }
            for (size_t i = 0; i < PRESET_N; i++) {
                mc_gate_radio_t r;
                if (ev.id != p.preset_items[i] || mc_gate_radio_get(app, &r) != MC_OK) {
                    continue;
                }
                r.freq_khz = PRESET[i].freq_khz;
                r.bw_x10 = PRESET[i].bw_x10;
                r.sf = PRESET[i].sf;
                r.cr = PRESET[i].cr;
                set_radio(&p, &r);
            }
            break;
        default:
            break;
        }
    }
}
