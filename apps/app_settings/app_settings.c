/* Settings: frontlight, display, energy, radio, apps (developer mode), system information. */
#include <stdio.h>
#include <stdlib.h>

#include "app_settings.h"

const mc_app_manifest_t app_settings_manifest = {
    .id = "os.mosscode.settings",
    .name = "Einstellungen",
    .version = "0.1.0",
    .caps = MC_CAP_FRONTLIGHT | MC_CAP_EPD_REFRESH | MC_CAP_SYSTEM,
    .psram_kib = 4,
    .stack_kib = 8, /* switching the developer mode checks the apps on the card */
    .icon = MC_ICON_SETTINGS,
};

enum { INFO_INTERVAL_MS = 30000 };

/* Standby choices: seconds and their text. */
static const struct {
    uint32_t s;
    const char *text;
} IDLE[] = {{60, "1 Minute"}, {120, "2 Minuten"}, {300, "5 Minuten"}, {900, "15 Minuten"}, {0, "Nie"}};
#define IDLE_N (sizeof(IDLE) / sizeof(IDLE[0]))

/* Radio presets that the MeshCore sources name (platformio.ini, docs/radio_presets.md);
 * everything else through "own values". The coding rate only affects sending. */
static const struct {
    const char *text;
    uint32_t freq_khz;
    uint16_t bw_x10;
    uint8_t sf, cr;
} PRESET[] = {
    {"EU/UK schmal (MeshCore-Standard)", 869618, 625, 8, 5},
    {"Portugal 868", 869618, 625, 7, 6},
};
#define PRESET_N (sizeof(PRESET) / sizeof(PRESET[0]))

static const int8_t POWER[] = {22, 17, 14, 10};
#define POWER_N (sizeof(POWER) / sizeof(POWER[0]))

typedef struct {
    mc_app_t *app;
    mc_ui_id_t light_on, level_text, level, refresh, devmode, version, uptime, apps, notes;
    mc_ui_id_t idle_text, idle_items[IDLE_N], sleep, battery;
    mc_ui_id_t radio_text, radio_stats, preset_items[PRESET_N], radio_input, radio_hint, power_items[POWER_N];
    bool on;
    int brightness;
} page_t;

static void show_level(page_t *p)
{
    char t[40];
    snprintf(t, sizeof(t), "Helligkeit: %d %%", p->brightness);
    mc_gate_ui_set_text(p->app, p->level_text, t);
}

static void show_power(page_t *p)
{
    mc_power_info_t pi;
    if (mc_gate_power_info(p->app, &pi) != MC_OK) {
        return;
    }
    char t[64];
    const char *idle = NULL;
    for (size_t i = 0; i < IDLE_N; i++) {
        if (IDLE[i].s == pi.idle_s) {
            idle = IDLE[i].text;
        }
    }
    if (idle) {
        snprintf(t, sizeof(t), "Ruhezustand nach: %s", idle);
    } else {
        snprintf(t, sizeof(t), "Ruhezustand nach: %u s", (unsigned)pi.idle_s);
    }
    mc_gate_ui_set_text(p->app, p->idle_text, t);
    if (pi.battery_percent < 0) {
        snprintf(t, sizeof(t), "Akku: unbekannt");
    } else {
        snprintf(t, sizeof(t), "Akku: %d %% (%d,%02d V)%s", pi.battery_percent, pi.battery_mv / 1000,
                 pi.battery_mv % 1000 / 10, pi.charging == 1 ? ", lädt" : "");
    }
    mc_gate_ui_set_text(p->app, p->battery, t);
}

/* "869,618 MHz", without trailing zeros. */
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
        snprintf(buf, size, "%u,%s MHz", (unsigned)(khz / 1000), f);
    }
}

static void show_radio(page_t *p)
{
    mc_gate_radio_t r;
    if (mc_gate_radio_get(p->app, &r) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->radio_text, "Kein Funk");
        return;
    }
    char mhz[24], t[96];
    format_mhz(mhz, sizeof(mhz), r.freq_khz);
    const char *preset = "eigene Werte";
    for (size_t i = 0; i < PRESET_N; i++) {
        if (PRESET[i].freq_khz == r.freq_khz && PRESET[i].bw_x10 == r.bw_x10 && PRESET[i].sf == r.sf) {
            preset = PRESET[i].text;
        }
    }
    snprintf(t, sizeof(t), "%s · %u,%u kHz · SF%u · %d dBm\nVoreinstellung: %s", mhz, r.bw_x10 / 10, r.bw_x10 % 10,
             r.sf, r.tx_dbm, preset);
    mc_gate_ui_set_text(p->app, p->radio_text, t);
    if (!r.ready) {
        snprintf(t, sizeof(t), "Das LoRa-Modul antwortet nicht.");
    } else if (r.rx) {
        snprintf(t, sizeof(t), "Empfangen: %u, gesendet: %u · zuletzt %d dBm, SNR %d dB", (unsigned)r.rx,
                 (unsigned)r.tx, r.last_rssi, r.last_snr);
    } else {
        snprintf(t, sizeof(t), "Empfangen: 0, gesendet: %u", (unsigned)r.tx);
    }
    mc_gate_ui_set_text(p->app, p->radio_stats, t);
}

static void set_radio(page_t *p, const mc_gate_radio_t *r)
{
    mc_err_t err = mc_gate_radio_set(p->app, r);
    mc_gate_ui_set_text(p->app, p->radio_hint, err == MC_OK ? "Übernommen." : "Diese Werte gehen nicht.");
    show_radio(p);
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
        mc_gate_ui_set_text(p->app, p->radio_hint, "Bitte so eingeben: MHz kHz SF, z. B. 869,618 62,5 8");
        return;
    }
    r.freq_khz = (uint32_t)(mhz * 1000.0 + 0.5);
    r.bw_x10 = (uint16_t)(khz * 10.0 + 0.5);
    r.sf = (uint8_t)sf;
    set_radio(p, &r);
}

static void show_info(page_t *p)
{
    mc_sysinfo_t si;
    if (mc_gate_sysinfo(p->app, &si) != MC_OK) {
        mc_gate_ui_set_text(p->app, p->version, "Keine Systeminfo");
        return;
    }
    char t[64];
    snprintf(t, sizeof(t), "Mosscode %s · Gate-ABI %u.%u", si.os_version, si.abi_major, si.abi_minor);
    mc_gate_ui_set_text(p->app, p->version, t);
    snprintf(t, sizeof(t), "Laufzeit: %u h %u min", (unsigned)(si.uptime_s / 3600), (unsigned)(si.uptime_s / 60 % 60));
    mc_gate_ui_set_text(p->app, p->uptime, t);
    snprintf(t, sizeof(t), "Apps: %u installiert, %u aktiv", (unsigned)si.apps_registered, (unsigned)si.apps_running);
    mc_gate_ui_set_text(p->app, p->apps, t);
    snprintf(t, sizeof(t), "Mitteilungen: %u", (unsigned)si.notifications);
    mc_gate_ui_set_text(p->app, p->notes, t);
    show_power(p);
    show_radio(p);
}

static mc_err_t build(page_t *p)
{
    mc_app_t *a = p->app;
    mc_err_t err;
#define ADD(kind, text, out)                                              \
    do {                                                                  \
        if ((err = mc_gate_ui_add(a, MC_UI_ROOT, kind, text, out)) != MC_OK) \
            return err;                                                   \
    } while (0)
    ADD(MC_UI_HEADING, "Frontlicht", NULL);
    ADD(MC_UI_SWITCH, "Licht an", &p->light_on);
    ADD(MC_UI_TEXT, "", &p->level_text);
    ADD(MC_UI_SLIDER, NULL, &p->level);
    ADD(MC_UI_HEADING, "Anzeige", NULL);
    ADD(MC_UI_TEXT, "Das E-Paper baut sich nach 10 Teilaktualisierungen selbst neu auf. Bei Schlieren hilft:", NULL);
    ADD(MC_UI_BUTTON, "Bildschirm neu aufbauen", &p->refresh);
    ADD(MC_UI_HEADING, "Energie", NULL);
    ADD(MC_UI_TEXT, "", &p->idle_text);
    mc_ui_id_t list;
    ADD(MC_UI_LIST, NULL, &list);
    for (size_t i = 0; i < IDLE_N; i++) {
        if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, IDLE[i].text, &p->idle_items[i])) != MC_OK) {
            return err;
        }
    }
    ADD(MC_UI_BUTTON, "Jetzt in den Ruhezustand", &p->sleep);
    ADD(MC_UI_HEADING, "Funk (LoRa)", NULL);
    ADD(MC_UI_TEXT, "", &p->radio_text);
    ADD(MC_UI_TEXT, "", &p->radio_stats);
    ADD(MC_UI_TEXT, "Alle Geräte im Netz brauchen dieselbe Frequenz, Bandbreite und SF.", NULL);
    ADD(MC_UI_LIST, NULL, &list);
    for (size_t i = 0; i < PRESET_N; i++) {
        if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, PRESET[i].text, &p->preset_items[i])) != MC_OK) {
            return err;
        }
    }
    ADD(MC_UI_INPUT, "Eigene Werte: MHz kHz SF …", &p->radio_input);
    ADD(MC_UI_TEXT, "", &p->radio_hint);
    ADD(MC_UI_TEXT, "Sendeleistung:", NULL);
    ADD(MC_UI_LIST, NULL, &list);
    for (size_t i = 0; i < POWER_N; i++) {
        char t[24];
        snprintf(t, sizeof(t), "%d dBm", POWER[i]);
        if ((err = mc_gate_ui_add(a, list, MC_UI_LIST_ITEM, t, &p->power_items[i])) != MC_OK) {
            return err;
        }
    }
    ADD(MC_UI_HEADING, "Apps", NULL);
    ADD(MC_UI_SWITCH, "Entwicklermodus", &p->devmode);
    ADD(MC_UI_TEXT, "Lädt auch Apps ohne Signatur von der SD-Karte. Nur für eigene Apps einschalten.", NULL);
    ADD(MC_UI_HEADING, "Über dieses Gerät", NULL);
    ADD(MC_UI_TEXT, "", &p->version);
    ADD(MC_UI_TEXT, "", &p->uptime);
    ADD(MC_UI_TEXT, "", &p->battery);
    ADD(MC_UI_TEXT, "", &p->apps);
    ADD(MC_UI_TEXT, "", &p->notes);
#undef ADD
    return MC_OK;
}

mc_err_t app_settings_main(mc_app_t *app)
{
    page_t p = {.app = app, .brightness = 50};
    mc_gate_frontlight_get(app, &p.on, &p.brightness);

    mc_err_t err = build(&p);
    if (err != MC_OK) {
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err; /* nothing to do without a display */
    }
    mc_gate_ui_set_value(app, p.light_on, p.on);
    mc_gate_ui_set_value(app, p.level, p.brightness);
    bool dev = false;
    mc_gate_devmode_get(app, &dev);
    mc_gate_ui_set_value(app, p.devmode, dev);
    show_level(&p);
    show_info(&p);

    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, INFO_INTERVAL_MS);
        if (err == MC_ERR_TIMEOUT) {
            show_info(&p);
            continue;
        }
        if (err != MC_OK) {
            return err;
        }
        switch (ev.kind) {
        case MC_UI_EV_QUIT:
            return MC_OK;
        case MC_UI_EV_FOREGROUND:
            show_info(&p);
            break;
        case MC_UI_EV_CHANGE:
            if (ev.id == p.radio_input) {
                radio_own_values(&p);
                break;
            }
            if (ev.id == p.devmode) {
                mc_gate_devmode_set(app, ev.value != 0);
                show_info(&p);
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
            }
            for (size_t i = 0; i < IDLE_N; i++) {
                if (ev.id == p.idle_items[i]) {
                    mc_gate_power_set_idle(app, IDLE[i].s);
                    show_power(&p);
                }
            }
            for (size_t i = 0; i < PRESET_N + POWER_N; i++) {
                mc_gate_radio_t r;
                bool preset = i < PRESET_N;
                if (ev.id != (preset ? p.preset_items[i] : p.power_items[i - PRESET_N]) ||
                    mc_gate_radio_get(app, &r) != MC_OK) {
                    continue;
                }
                if (preset) {
                    r.freq_khz = PRESET[i].freq_khz;
                    r.bw_x10 = PRESET[i].bw_x10;
                    r.sf = PRESET[i].sf;
                    r.cr = PRESET[i].cr;
                } else {
                    r.tx_dbm = POWER[i - PRESET_N];
                }
                set_radio(&p, &r);
            }
            break;
        default:
            break;
        }
    }
}
