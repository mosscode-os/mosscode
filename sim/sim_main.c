/*
 * Mosscode simulator: runs the OS boot on the PC with an SDL window as the
 * E-paper panel and the mouse as touch. Colored frames show which refresh
 * the planner chose: green = fast partial, blue = gray partial, red = full.
 *
 * Mouse: tap apps, the bell (marks notifications read) and the arrow in the
 * status bar (back home). Keys: 1 = open the clock, f = full refresh,
 * r = colored refresh frames on/off, s = standby (a click wakes it up),
 * n = the next simulated NFC tag into the field (NTAG215, MIFARE Classic,
 * ICODE SLIX, none), p = a simulated phone reads the emulated tag,
 * c = take the microSD card out or put it back,
 * q/Esc = quit.
 *
 * Options: --scale P  window size in percent of 480x800 (default 100)
 *          --real-size  show the panel at its physical size (3.97", 235 ppi)
 *          --monitor-ppi N  pixel density of the monitor for --real-size
 *                     (default: asked from SDL, else 96)
 *          --demo     run a scripted sequence
 *          --headless no window (with --demo)
 *          --screenshot FILE.bmp  save the panel at the end
 *          --lang CODE  switch to this language after the start (a pack must be on the card)
 *          --store-url URL  load the store catalog from URL/index.json (https, http, file)
 *          --ota-url URL    look for OS updates in URL (os.json)
 *          --devmode  switch the developer mode on (unpacked, unsigned apps from the card)
 *          --open ID  open this app after the start; with --headless: take its
 *                     picture (--screenshot) once it waits for input, then end
 *                     (SDK: tools/run-app.sh)
 *          --tour       open the built-in apps one after another and take a picture of each
 *                       (with --shots; also headless), e.g. to look at a language
 *          --shots DIR  save numbered pictures at the steps of the demo
 *          --clean    pictures without the colored refresh frames
 *          --epd-ms P,F  duration of a partial and a full refresh in ms
 *                     (default 400,2000; with --demo 0,0)
 *          --sd DIR   use the directory DIR as microSD card (/sd)
 *          --flash DIR  use the directory DIR as the flash storage (/flash)
 *          --catalog-key FILE  trust the catalog key in FILE (64 hex digits,
 *                     as written by "spore keygen")
 * Environment: MC_SIM_RADIO_PORT  UDP port of the simulated radio (default
 *                     47777); simulators on different ports do not hear each other.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_clock.h"
#include "app_hello.h"
#include "mc_alarm.h"
#include "mc_boot.h"
#include "mc_clock.h"
#include "mc_net.h"
#include "mc_ota.h"
#include "mc_pkg.h"
#include "mc_crypto.h"
#include "mc_display.h"
#include "mc_fonts.h"
#include "mc_fs.h"
#include "mc_lang.h"
#include "mc_mesh.h"
#include "mc_power.h"
#include "mc_shell.h"
#include "mc_tasks.h"
#include "lvgl.h"
#include "sdl_panel.h"
#include "sim_nfc.h"
#include "sim_radio.h"

static sim_panel_t s_panel;

/* ---- power: standby until a click, a fixed battery ----------------------- */

static SDL_mutex *s_wake_lock;
static SDL_cond *s_wake_cond;
static bool s_asleep, s_woken; /* under s_wake_lock */

static bool sim_sleep(void *ctx, uint32_t max_ms)
{
    (void)ctx;
    SDL_LockMutex(s_wake_lock);
    s_woken = false;
    s_asleep = true;
    while (!s_woken) {
        int rc = SDL_CondWaitTimeout(s_wake_cond, s_wake_lock, max_ms == UINT32_MAX ? 1000 : max_ms);
        if (rc == SDL_MUTEX_TIMEDOUT && max_ms != UINT32_MAX) {
            break;
        }
    }
    bool woken = s_woken;
    s_asleep = false;
    SDL_UnlockMutex(s_wake_lock);
    return woken;
}

/* Wakes the device if it sleeps; true if it did (the event is used up). */
static bool sim_wake(void)
{
    SDL_LockMutex(s_wake_lock);
    bool asleep = s_asleep;
    if (asleep) {
        s_woken = true;
        SDL_CondSignal(s_wake_cond);
    }
    SDL_UnlockMutex(s_wake_lock);
    return asleep;
}

/* The device's keys: held while the K key is down (interactive) or the demo
 * holds them. */
static atomic_int s_key_down; /* C11, not SDL: the power task asks until the process ends */

static bool sim_key_down(void *ctx)
{
    (void)ctx;
    return atomic_load(&s_key_down) != 0;
}

/* Switching off: the simulator stays on like a device on USB power (the OS
 * then takes its "off" picture away again). */
static atomic_int s_power_offs;

static void sim_power_off(void *ctx)
{
    (void)ctx;
    atomic_fetch_add(&s_power_offs, 1);
    printf("power off (the simulator stays on)\n");
}

static int sim_battery_mv(void *ctx)
{
    (void)ctx;
    return 3920; /* about 64 % */
}

static int sim_charging(void *ctx)
{
    (void)ctx;
    return 0;
}

/* The simulator has no buzzer: the log says when it would sound. */
static void sim_ring(void *ctx, bool on)
{
    (void)ctx;
    printf("buzzer %s\n", on ? "on" : "off");
}

/* PaperMono: 3.97" diagonal at 480 x 800 -> about 235 pixels per inch. */
enum { PANEL_PPI = 235 };

static void update_title(void)
{
    mc_display_stats_t st;
    mc_display_get_stats(&st);
    char title[128];
    snprintf(title, sizeof(title), "Mosscode Sim | fast %u | gray %u | full %u | partial %u/%d", st.fast, st.gray,
             st.full, st.partial_since_full, MC_DISPLAY_PARTIAL_LIMIT);
    sim_panel_set_title(&s_panel, title);
}

static void print_refreshes(const mc_display_stats_t *before)
{
    mc_display_stats_t after;
    mc_display_refresh_idle(10000); /* the refreshes run in their own task */
    sim_panel_poll(&s_panel);
    mc_display_get_stats(&after);
    for (uint32_t i = before->full; i < after.full; i++) printf("refresh: full\n");
    for (uint32_t i = before->gray; i < after.gray; i++) printf("refresh: gray\n");
    for (uint32_t i = before->fast; i < after.fast; i++) printf("refresh: fast\n");
    update_title();
}

/* Runs LVGL for @p ms milliseconds (for things that take real time: a clock
 * that ticks, a radio partner) and prints the refreshes it caused. */
static void pump(int ms)
{
    mc_display_stats_t before;
    mc_display_get_stats(&before);
    for (int t = 0; t < ms; t += 20) {
        mc_display_ui_step();
        sim_panel_poll(&s_panel);
        SDL_Delay(20);
    }
    print_refreshes(&before);
}

/* Runs LVGL until everything is done: all apps wait for their next event,
 * nothing is left to draw and the panel is idle, for QUIET_MS in a row (at
 * most 10 s). Faster than a fixed wait, and it waits longer when the machine
 * is slow (sanitizers). */
enum { STEP_MS = 10, QUIET_MS = 100, SETTLE_MAX_MS = 10000 };

static void settle(void)
{
    mc_display_stats_t before;
    mc_display_get_stats(&before);
    int quiet = 0;
    for (int t = 0; t < SETTLE_MAX_MS && quiet < QUIET_MS; t += STEP_MS) {
        mc_display_ui_step();
        mc_display_ui_render_now(); /* draw what the apps changed right away */
        bool idle = mc_shell_apps_idle() && mc_display_refresh_idle(0);
        quiet = idle ? quiet + STEP_MS : 0;
        sim_panel_poll(&s_panel);
        SDL_Delay(STEP_MS);
    }
    print_refreshes(&before);
}

static const char *s_shots;
static bool s_clean; /* pictures without refresh frames */
static int s_shot_no;

static void shot(void)
{
    if (!s_shots) {
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/shot%02d.bmp", s_shots, ++s_shot_no);
    if (sim_panel_save_bmp(&s_panel, path, !s_clean) != MC_OK) {
        fprintf(stderr, "cannot save %s\n", path);
    }
}

/* Simulated finger tap at panel coordinates: down long enough for LVGL to
 * read it (two input periods), then up, then wait until it is handled. */
static void tap(int x, int y)
{
    mc_display_pointer(x, y, true);
    for (int t = 0; t < 80; t += STEP_MS) {
        mc_display_ui_step();
        SDL_Delay(STEP_MS);
    }
    mc_display_pointer(x, y, false);
    settle();
}

/* ---- finding widgets by their text: the demo taps what a person would read --- */

static bool s_demo_failed;

/* Depth first: the @p nth shown label (or input by its placeholder) whose text
 * starts with @p want. */
static bool s_contains; /* find_in: the text anywhere in a label, not only at its start */

static lv_obj_t *find_in(lv_obj_t *o, const char *want, int *nth)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    const char *t = NULL;
    if (lv_obj_check_type(o, &lv_label_class)) {
        t = lv_label_get_text(o);
    } else if (lv_obj_check_type(o, &lv_textarea_class)) {
        t = lv_textarea_get_placeholder_text(o);
    }
    if (t && (s_contains ? strstr(t, want) != NULL : strncmp(t, want, strlen(want)) == 0) && (*nth)-- == 0) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_in(lv_obj_get_child(o, (int32_t)i), want, nth);
        if (r) {
            return r;
        }
    }
    return NULL;
}

/* First shown object of a class. */
static lv_obj_t *find_class(lv_obj_t *o, const lv_obj_class_t *cls)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, cls)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_class(lv_obj_get_child(o, (int32_t)i), cls);
        if (r) {
            return r;
        }
    }
    return NULL;
}

/* Scrolls @p o into view and returns its middle; caller holds the UI lock. */
static void middle_of(lv_obj_t *o, int *x, int *y, int pct)
{
    lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
    lv_obj_update_layout(lv_screen_active());
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    *x = a.x1 + (a.x2 - a.x1) * pct / 100;
    *y = (a.y1 + a.y2) / 2;
}

/* What to tap: @p want, else (switch) the switch in its row, else (slider) at @p pct. */
typedef enum { AT_TEXT, AT_SWITCH, AT_SLIDER } at_t;

static bool tap_at(const char *want, int nth, at_t kind, int pct)
{
    int x = 0, y = 0;
    lv_obj_t *o = NULL;
    /* apps build their pages in their own task: wait up to 5 s for it
     * (with the sanitizers everything is a lot slower) */
    for (int tries = 0; !o && tries < 50; tries++) {
        if (tries) {
            settle();
        }
        int n = nth;
        mc_display_ui_lock();
        if (kind == AT_SLIDER) {
            o = find_class(lv_screen_active(), &lv_slider_class);
        } else {
            o = find_in(lv_layer_top(), want, &n);
            if (!o) {
                n = nth;
                o = find_in(lv_screen_active(), want, &n);
            }
            if (o && kind == AT_SWITCH) {
                o = find_class(lv_obj_get_parent(o), &lv_switch_class);
            }
        }
        if (o) {
            middle_of(o, &x, &y, kind == AT_SLIDER ? pct : 50);
        }
        mc_display_ui_unlock();
    }
    if (!o) {
        fprintf(stderr, "demo: \"%s\" not found\n", want ? want : "slider");
        s_demo_failed = true;
        return false;
    }
    settle(); /* it may have scrolled */
    tap(x, y);
    return true;
}

static void tap_text(const char *want)
{
    tap_at(want, 0, AT_TEXT, 50);
}

/* Waits up to @p max_ms for a text to show (an answer over the radio). With
 * @p scroll it is scrolled into view (to take a picture of that part). */
static bool wait_text(const char *want, int max_ms, bool scroll)
{
    lv_obj_t *o = NULL;
    for (int t = 0; !o && t <= max_ms; t += 100) {
        int n = 0, x, y;
        mc_display_ui_lock();
        o = find_in(lv_screen_active(), want, &n);
        if (o && scroll) {
            middle_of(o, &x, &y, 50);
        }
        mc_display_ui_unlock();
        if (!o) {
            pump(100);
        }
    }
    if (!o) {
        fprintf(stderr, "demo: \"%s\" not found\n", want);
        s_demo_failed = true;
    }
    settle();
    return o != NULL;
}

/* As wait_text, for a text anywhere in a label (a state in a caption). */
static bool wait_contains(const char *want, int max_ms)
{
    s_contains = true;
    bool r = wait_text(want, max_ms, false);
    s_contains = false;
    return r;
}

/* Page caches of the reader on the card. */
static bool count_cache(void *ctx, const char *name, const mc_fs_stat_t *st)
{
    (void)st;
    size_t n = strlen(name);
    *(int *)ctx += n > 5 && strcmp(name + n - 5, ".fibp") == 0;
    return true;
}

static int reader_caches(void)
{
    int n = 0;
    mc_fs_list("/sd/data/os.mosscode.reader", count_cache, &n);
    return n;
}

/* Black pixels on the panel below the status bar: is there text? */
static int ink(void)
{
    int n = 0;
    mc_display_ui_lock();
    for (int y = 40; y < MC_DISPLAY_H; y += 2) {
        for (int x = 0; x < MC_DISPLAY_W; x += 2) {
            n += mc_display_get_pixel(x, y) == MC_GRAY_BLACK;
        }
    }
    mc_display_ui_unlock();
    return n;
}

static void expect_ink(const char *what, int min)
{
    int n = ink();
    if (n < min) {
        fprintf(stderr, "demo: %s: only %d black pixels\n", what, n);
        s_demo_failed = true;
    }
}

/* Checks that a text is on the screen now (not scrolled out of sight). */
static void expect_visible(const char *want)
{
    int n = 0;
    mc_display_ui_lock();
    lv_obj_update_layout(lv_screen_active());
    lv_obj_t *o = find_in(lv_screen_active(), want, &n);
    lv_area_t a = {0, 0, -1, -1};
    if (o) {
        lv_obj_get_coords(o, &a);
    }
    mc_display_ui_unlock();
    if (!o || a.y1 < 0 || a.y2 >= MC_DISPLAY_H) {
        fprintf(stderr, "demo: \"%s\" not in sight (y %d..%d)\n", want, (int)a.y1, (int)a.y2);
        s_demo_failed = true;
    }
}

/* Only scrolls to a text (to take a picture of that part of the page). */
static void scroll_to(const char *want)
{
    wait_text(want, 5000, true);
}

/* The pill in the status bar: back to the home screen. */
static void back_home(void)
{
    tap_text(LV_SYMBOL_LEFT);
}

/* A long press: leaves a canvas (it covers the status bar) for the home screen. */
static void long_press(void)
{
    mc_display_pointer(240, 300, true);
    pump(1200);
    mc_display_pointer(240, 300, false);
    settle();
}

/* Centers of the keys of the OS keyboard (German layout, bottom 280 px). */
typedef struct {
    char c;
    int x, y;
} sim_key_t;

static const sim_key_t KEYS[] = {
    {'q', 25, 557}, {'w', 68, 557}, {'e', 111, 557}, {'r', 154, 557}, {'t', 197, 557}, {'z', 240, 557},
    {'u', 283, 557}, {'i', 326, 557}, {'o', 369, 557}, {'p', 412, 557},
    {'a', 25, 626}, {'s', 68, 626}, {'d', 111, 626}, {'f', 154, 626}, {'g', 197, 626}, {'h', 240, 626},
    {'j', 283, 626}, {'k', 326, 626}, {'l', 369, 626},
    {'y', 87, 694}, {'x', 131, 694}, {'c', 174, 694}, {'v', 218, 694}, {'b', 262, 694}, {'n', 305, 694},
    {'m', 349, 694}, {' ', 240, 763}, {'\n', 443, 763}, /* newline = OK key */
};

static void kb_press(const char *label);

/* Types letters, space and OK by tapping; digits and signs (one byte each)
 * through the symbol layer of the OS keyboard. */
static void type(const char *text)
{
    for (const char *c = text; *c; c++) {
        bool done = false;
        for (size_t k = 0; k < sizeof(KEYS) / sizeof(KEYS[0]) && !done; k++) {
            if (KEYS[k].c == *c) {
                tap(KEYS[k].x, KEYS[k].y);
                done = true;
            }
        }
        if (!done) {
            char key[2] = {*c, '\0'};
            kb_press("1#");
            kb_press(key);
            kb_press("abc");
        }
    }
}

/* Presses a key of the OS keyboard by its label (the keys are no LVGL
 * objects to tap): selects it and sends the event a tap would send. */
static void kb_press(const char *label)
{
    bool found = false;
    mc_display_ui_lock();
    lv_obj_t *kb = find_class(lv_screen_active(), &lv_keyboard_class);
    for (uint32_t i = 0; kb && !found; i++) {
        const char *t = lv_buttonmatrix_get_button_text(kb, i);
        if (!t) {
            break;
        }
        if (strcmp(t, label) == 0) {
            lv_buttonmatrix_set_selected_button(kb, i);
            lv_obj_send_event(kb, LV_EVENT_VALUE_CHANGED, NULL);
            found = true;
        }
    }
    mc_display_ui_unlock();
    if (!found) {
        fprintf(stderr, "demo: key \"%s\" not found\n", label);
        s_demo_failed = true;
    }
    settle();
}

/* True if the OS keyboard shows a key with this label. */
static bool kb_has(const char *label)
{
    bool found = false;
    mc_display_ui_lock();
    lv_obj_t *kb = find_class(lv_screen_active(), &lv_keyboard_class);
    for (uint32_t i = 0; kb && !found; i++) {
        const char *t = lv_buttonmatrix_get_button_text(kb, i);
        if (!t) {
            break;
        }
        found = strcmp(t, label) == 0;
    }
    mc_display_ui_unlock();
    return found;
}

/* Confirms an install: "Erlauben und installieren" for apps with rights. */
static void confirm_install(void)
{
    int n = 0;
    mc_display_ui_lock();
    bool rights = find_in(lv_screen_active(), "Erlauben", &n) != NULL;
    mc_display_ui_unlock();
    tap_text(rights ? "Erlauben" : "Installieren");
    mc_tasks_wait_idle(1000);
    settle();
}

/* Links as another MeshCore app shares them, in MeshCore's clipboard.txt. */
static void clipboard_links(void)
{
    static const char links[] =
        "meshcore://contact/add?name=Turm%20am%20Hang&public_key="
        "4D6F6F73546F776572416D48616E674D6F6F73546F776572416D48616E670102&type=2\n"
        "meshcore://channel/add?name=Wanderer&secret=57616E64657265722D4D6F6F732D3031\n";
    if (mc_fs_app_write("os.mosscode.meshcore", "clipboard.txt", links, sizeof(links) - 1, 0) != MC_OK) {
        fprintf(stderr, "demo: clipboard.txt not written\n");
        s_demo_failed = true;
    }
}

/* @p s somewhere in the first @p n bytes of @p buf. */
static bool has_bytes(const uint8_t *buf, int n, const char *s)
{
    size_t l = strlen(s);
    for (int i = 0; i + (int)l <= n; i++) {
        if (memcmp(buf + i, s, l) == 0) {
            return true;
        }
    }
    return false;
}

/* The card goes or comes as on the device (board task): unmount or mount, then the OS scans. */
static char s_sd_dir[512];

static void sim_sd_change(bool present)
{
    if (!s_sd_dir[0] || mc_fs_mounted("sd") == present) {
        return;
    }
    if (present) {
        mc_fs_mount("sd", s_sd_dir);
    } else {
        mc_fs_unmount("sd");
    }
    mc_boot_sd_changed(present);
    printf("microSD %s\n", present ? "in" : "out");
    settle();
}

static void run_demo(bool headless)
{
    mc_shell_set_paused_max(0); /* the steps expect apps to start afresh; pausing comes at the end */
    (void)headless;
    mc_power_set_idle_timeout_s(0); /* the demo never goes to standby by itself */
    pump(400); /* touches in the first 300 ms after start are dropped (as after waking) */
    shot(); /* 1 home */

    tap_text("Uhr");
    shot(); /* 2 clock */
    tap_at("Sekunden anzeigen", 0, AT_SWITCH, 0);
    pump(2200);
    shot(); /* 3 clock with seconds */
    back_home();

    tap_text("Hallo");
    for (int i = 0; i < 3; i++) {
        tap_text("Mitteilung senden");
    }
    shot(); /* 4 hello */
    back_home();

    tap_text("Notizen");
    tap_text("Neue Notiz");
    type("milch\n");
    tap_text("Neue Notiz");
    type("brot");
    shot(); /* 5 notes with keyboard */
    type("\n");
    tap_text("Neue Notiz");
    type("moos giessen\n");
    tap_text("brot"); /* tick off */
    shot(); /* 6 notes */
    back_home();

    tap_text("Store");
    shot(); /* 7 store */
    tap_text("Zähler");
    shot(); /* 8 details */
    tap_text("Installieren");
    shot(); /* 9 rights */
    confirm_install();
    shot(); /* 10 installed */
    back_home();

    tap_text("Zähler"); /* a WebAssembly app from the card */
    for (int i = 0; i < 12; i++) {
        tap_text("+1");
    }
    shot(); /* 11 counter */
    back_home();

    /* The reader (built in, FreeInkBook): the test books on the card, an
     * EPUB with its menu and contents, then the text file. */
    tap_text("Leser");
    settle();
    shot(); /* 12 books */
    tap_text("Flechten und Moose");
    settle();
    expect_ink("EPUB, first page", 3000);
    shot(); /* 13 first page of the EPUB */
    int before = ink();
    tap(400, 400); /* right side: next page */
    settle();
    if (ink() == before) {
        fprintf(stderr, "demo: the reader did not turn the page\n");
        s_demo_failed = true;
    }
    tap(240, 40); /* the top edge: menu */
    settle();
    shot(); /* 14 menu with contents */
    tap_text("3. Zeit haben");
    settle();
    expect_ink("EPUB, chapter 3", 1000);
    tap(240, 40);
    tap_text("Bücherliste");
    tap_text("Vom Moos");
    settle();
    expect_ink("text file, first page", 3000);
    shot(); /* 15 first page of the text file */
    tap(400, 400); /* right side: next page */
    settle();
    shot(); /* 16 second page */
    long_press();
    /* A book taken off the card: its page caches go when the list shows. */
    static char book[8192];
    size_t book_len = 0;
    int caches = reader_caches();
    if (mc_fs_read_file("/sd/books/Vom Moos.txt", book, sizeof(book), &book_len) == MC_OK &&
        mc_fs_remove("/sd/books/Vom Moos.txt") == MC_OK) {
        tap_text("Leser"); /* the last book is gone: the list */
        wait_text("Flechten und Moose", 3000, false);
        back_home();
        if (caches == 0 || reader_caches() >= caches) {
            fprintf(stderr, "demo: page caches of a removed book stayed (%d -> %d)\n", caches, reader_caches());
            s_demo_failed = true;
        }
        mc_fs_write_file("/sd/books/Vom Moos.txt", book, book_len);
    }

    tap_text("MeshCore");
    tap_text("Einstellungen");
    tap_text("Bekannt machen");
    tap_text("6 h"); /* and every 6 hours by itself */
    /* no GPS: the own position is typed in by hand (digits from the symbol layer) */
    scroll_to("Breite, Länge");
    tap_text("Breite, Länge");
    type("52.52, 13.405\n");
    mc_mesh_prefs_t prefs;
    mc_mesh_get_prefs(&prefs);
    if (prefs.lat_e6 != 52520000 || prefs.lon_e6 != 13405000) {
        fprintf(stderr, "demo: typed position not taken (%ld, %ld)\n", (long)prefs.lat_e6, (long)prefs.lon_e6);
        s_demo_failed = true;
    }
    tap_text("Bereich");
    tap_text("← Chats");
    tap_text("Einstellungen");
    scroll_to("Position");
    shot(); /* 17 MeshCore settings: position, automatic advert */
    tap_text("Bereich, z. B.");
    type("bayern\n"); /* floods only through repeaters of this region */
    settle();
    scroll_to("Floods tragen");
    shot(); /* 18 MeshCore settings: flood scope */
    for (int t = 0; t < 15000 && mc_mesh_contact_count() == 0; t += 100) {
        pump(100); /* the echo partner answers with its advert */
    }
    tap_text("← Chats");
    expect_visible("MeshCore"); /* a new page starts at the top, not where the long one was */
    shot(); /* 19 MeshCore: chats */
    tap_text("Kontakte");
    shot(); /* 20 contacts */
    clipboard_links();
    tap_text("Kontakt hinzufügen");
    tap_text("Von der Karte laden");
    settle();
    shot(); /* 21 new contact: a repeater and a channel from the card */
    tap_text("← Kontakte");
    tap_text("Turm am Hang");
    tap_text("Weg von Hand");
    type("ab cd\n"); /* over two repeaters */
    settle();
    tap_text("Trace");
    settle();
    scroll_to("Warte auf Antwort");
    shot(); /* 22 repeater: path by hand, trace on its way */
    tap_text("Verwaltung");
    scroll_to("Turm am Hang");
    shot(); /* 23 repeater: login, status, telemetry, regions */
    tap_text("← Zurück");
    tap_text("← Zurück");
    tap_text("Echo");
    settle();
    shot(); /* 24 contact details */
    tap_text("Ping");
    wait_text("Antwort nach", 15000, true); /* there and back */
    shot(); /* 25 ping: path and battery */
    tap_text("Telemetrie");
    tap_text("Telemetrie abfragen");
    wait_text("Spannung", 15000, true); /* there and back */
    shot(); /* 26 telemetry: battery and the shared position */
    tap_text("← Zurück");
    tap_text("Als Link teilen");
    scroll_to("Mit der MeshCore-App");
    shot(); /* 27 contact as QR code */
    tap_text("Nachricht schreiben");
    tap_text("Nachricht");
    type("hallo moos\n");
    wait_text("Echo: hallo moos", 15000, false); /* sent, confirmed, echo back */
    shot(); /* 28 chat */
    tap_text("hallo moos");
    shot(); /* 29 message details */
    tap_text("← Zurück");
    tap_text("Nachricht"); /* the compose area: a message the radio would cut is kept */
    for (int i = 0; i < 8; i++) {
        type("eine lange nachricht ");
    }
    type("\n");
    wait_contains("Zu lang: 168 von", 3000);
    tap_text("← Chats");
    shot(); /* 30 chats */
    tap_text("Positionen");
    shot(); /* 31 positions: distance and direction */
    tap_text("← Chats");
    tap_text("Kanal hinzufügen");
    tap_text("#name");
    type("moos\n"); /* a new private channel */
    settle();
    tap_text("moos");
    settle();
    shot(); /* 32 channel settings with its key */
    tap_text("Kanal teilen");
    scroll_to("Mit der MeshCore-App");
    shot(); /* 33 channel as QR code */
    back_home();
    tap_text("MeshCore"); /* a hashtag channel: its key comes from the name */
    tap_text("Kanal hinzufügen");
    tap_text("#name");
    type("#moos-test\n");
    wait_contains("#moos-test", 3000);
    tap_text("#moos-test"); /* its settings: a scope of its own */
    scroll_to("Bereich (Region)");
    tap_text("eigener");
    tap_text("Bereich, z. B.");
    type("de-he\n");
    wait_contains("tragen den Bereich #de-he", 3000);
    back_home();

    tap_text("Store"); /* the radio log uses the mesh imports */
    tap_text("Funkbuch");
    shot(); /* 34 radiolog details */
    tap_text("Installieren");
    shot(); /* 35 radiolog rights */
    confirm_install();
    back_home();
    settle();
    shot(); /* 36 home with Funkbuch */
    tap_text("Funkbuch");
    pump(2500);
    shot(); /* 37 Funkbuch */
    back_home();

    /* MeshCore is built in, but can be removed (here with its data: the next
     * install is a new node) and installed again */
    tap_text("Store");
    tap_text("Meine Apps");
    tap_text("MeshCore");
    shot(); /* 38 MeshCore in the store */
    tap_text("Entfernen");
    shot(); /* 39 remove MeshCore */
    tap_text("Entfernen");
    mc_tasks_wait_idle(1000);
    back_home();
    settle();
    shot(); /* 40 home without MeshCore */
    tap_text("Store");
    tap_text("MeshCore");
    tap_text("Installieren");
    confirm_install();
    back_home();
    settle();

    tap_text("Einstellungen");
    tap_at("Frontlicht", 0, AT_SWITCH, 0); /* light on */
    tap_at(NULL, 0, AT_SLIDER, 75);        /* brightness ~75 % */
    sim_panel_poll(&s_panel);
    shot(); /* 41 settings with frontlight */
    scroll_to("Sendeleistung");
    sim_panel_poll(&s_panel);
    shot(); /* 42 settings: radio */
    back_home();
    mc_tasks_wait_idle(1000);
    settle();
    shot(); /* 43 home with notifications and frontlight */

    mc_power_sleep_now();
    for (int i = 0; i < 200 && !mc_power_sleeping(); i++) {
        SDL_Delay(10);
    }
    pump(400); /* the power task builds or removes the standby screen */
    shot(); /* 44 standby */
    sim_wake();
    for (int i = 0; i < 200 && mc_power_sleeping(); i++) {
        SDL_Delay(10);
    }
    pump(400); /* the power task builds or removes the standby screen */

    mc_alarm_timer_start(1); /* as if set in the clock app */
    for (int i = 0; i < 300 && !mc_alarm_ringing(); i++) {
        SDL_Delay(10);
    }
    pump(600);
    shot(); /* 45 timer rings */
    tap(240, 400); /* tap: stop */
    settle();
    printf("ringing: %s\n", mc_alarm_ringing() ? "yes" : "no");

    /* The 40C3 name badge draws its own picture (CANVAS) from files in its package. */
    tap_text("Store");
    tap_text("40C3_Namebadge");
    tap_text("Installieren");
    confirm_install();
    back_home();
    tap_text("40C3_Namebadge");
    settle();
    shot(); /* 46 badge: the name first */
    tap_text("Vorname");
    type("mossi\n");
    settle();
    shot(); /* 47 badge editor */
    tap(400, 507); /* head: next */
    tap(400, 559); /* eyes: next */
    tap(80, 663);  /* mouth: back */
    for (int i = 0; i < 3; i++) {
        tap(400, 611); /* nose: forward up to "nichts" */
    }
    settle();
    shot(); /* 48 editor with other parts */
    tap(360, 766); /* FERTIG */
    settle();
    shot(); /* 49 badge */
    /* Holding the device's key switches off; the badge stays on the E-paper
     * (no "switched off" picture over it). */
    atomic_store(&s_key_down, 1);
    pump(MC_POWER_KEY_OFF_MS + 400);
    atomic_store(&s_key_down, 0);
    if (atomic_load(&s_power_offs) != 1) {
        fprintf(stderr, "demo: the long key press did not switch off\n");
        s_demo_failed = true;
    }
    {
        int n = 0;
        mc_display_ui_lock();
        bool overlay = find_in(lv_layer_top(), "Ausgeschaltet", &n) != NULL;
        mc_display_ui_unlock();
        if (overlay) {
            fprintf(stderr, "demo: \"Ausgeschaltet\" covers the badge\n");
            s_demo_failed = true;
        }
    }
    shot(); /* 50 switched off: the badge stays */
    pump(3500); /* mc_power_off gives up after 3 s (the simulator stays on) */
    mc_power_sleep_now();
    for (int i = 0; i < 200 && !mc_power_sleeping(); i++) {
        SDL_Delay(10);
    }
    pump(400); /* the power task builds or removes the standby screen */
    shot(); /* 51 standby keeps the badge */
    sim_wake();
    for (int i = 0; i < 200 && mc_power_sleeping(); i++) {
        SDL_Delay(10);
    }
    pump(400); /* the power task builds or removes the standby screen */
    long_press(); /* leaves the badge */
    printf("badge left: %s\n", mc_shell_foreground() ? "no" : "yes");

    /* Languages: English is built in; Polish comes from a language pack in
     * the store, with a font for the letters beyond Latin-1. Switching
     * restarts the apps in the new language. */
    tap_text("Einstellungen");
    tap_text("English");
    wait_text("Language", 5000, false);
    shot(); /* 52 settings in English */
    back_home();
    wait_text("Notifications", 3000, false);
    shot(); /* 53 home in English */
    tap_text("Store");
    tap_text("Polish (test)");
    shot(); /* 54 a language pack in the store */
    tap_text("Install");
    tap_at("Install", 1, AT_TEXT, 50); /* confirm (after the heading "Install …?"): no permissions to ask */
    mc_tasks_wait_idle(1000);
    wait_text("Installed", 5000, false);
    back_home();
    tap_text("Settings");
    tap_text("Polski");
    wait_text("Język", 5000, false);
    lv_font_glyph_dsc_t g;
    mc_display_ui_lock();
    bool glyph = lv_font_get_glyph_dsc(&mc_font_20, &g, 0x119 /* ę */, 0);
    mc_display_ui_unlock();
    if (!glyph) {
        fprintf(stderr, "demo: the language pack's font is missing\n");
        s_demo_failed = true;
    }
    shot(); /* 55 settings in Polish from the pack */
    back_home();
    wait_text("Powiadomienia", 3000, false);
    shot(); /* 56 home in Polish */
    tap_text("Ustawienia");
    tap_text("Deutsch");
    wait_text("Sprache", 5000, false);
    back_home();
    wait_text("Mitteilungen", 3000, false);
    printf("language: back to German\n");

    /* Keyboards: a keyboard pack from the store, switched on in the settings;
     * the keyboard key changes to it, its own layer brings ł. */
    tap_text("Store");
    tap_text("Nächste Seite"); /* six apps per page; the built-in ones come first */
    tap_text("Tastatur Polnisch");
    tap_text("Installieren");
    confirm_install();
    wait_text("Installiert", 5000, false);
    back_home();
    tap_text("Einstellungen");
    tap_text("Polski (QWERTY)");
    scroll_to("Polski (QWERTY)");
    shot(); /* 57 settings: two keyboard layouts on */
    back_home();
    tap_text("Notizen");
    tap_text("Neue Notiz");
    for (int i = 0; i < 3 && !kb_has("ąę"); i++) {
        kb_press(LV_SYMBOL_KEYBOARD); /* English is on too, from the language part */
    }
    kb_press("ąę");
    shot(); /* 58 the Polish layout's own layer */
    kb_press("ł");
    kb_press("abc");
    kb_press("a");
    kb_press(LV_SYMBOL_OK);
    wait_text("ła", 3000, false);
    shot(); /* 59 a note with ł */
    back_home();
    tap_text("Einstellungen");
    tap_text("Polski (QWERTY)"); /* off again */
    back_home();
    printf("keyboard: Polish typed\n");

    /* Device test: clock, battery, card and radio at once; the display,
     * ghosting, touch (three crosses), frontlight, buzzer and NFC asked step by step. */
    tap_text("Gerätetest");
    wait_text("Uhrzeit", 3000, false);
    tap_text("Anzeige");
    pump(300);
    tap(240, 300); /* the test picture: tap to go on */
    tap_text("Ja");
    mc_display_stats_t st;
    mc_display_get_stats(&st);
    uint32_t fulls = st.full;
    tap_text("Schlieren");
    tap_text("Start");
    /* after a full refresh the board switches with partial refreshes until
     * the next one would be full; the last one shows the white field */
    for (int i = 0; i < 1500 && (st.full == fulls || st.partial_since_full < MC_DISPLAY_PARTIAL_LIMIT); i++) {
        pump(20);
        mc_display_get_stats(&st);
    }
    if (st.partial_since_full < MC_DISPLAY_PARTIAL_LIMIT) {
        fprintf(stderr, "demo: the ghosting test stopped after %u partial refreshes\n",
                (unsigned)st.partial_since_full);
        s_demo_failed = true;
    }
    pump(500); /* the app waits for the tap */
    tap(240, 400);
    tap_text("Ja");
    wait_text("sauber nach 10 Teil-Refreshs", 3000, false);
    tap_text("Touch");
    pump(300);
    tap(60, 60);
    tap(420, 60);
    tap(60, 740);
    tap_text("Frontlicht");
    pump(3500); /* bright, then dim */
    tap_text("Ja");
    scroll_to("Summer");
    tap_text("Summer");
    for (int i = 0; i < 300 && !mc_alarm_ringing(); i++) {
        pump(10);
    }
    pump(800); /* the shell shows the notice (top layer) with its next UI tick */
    tap(240, 400); /* the ringing notice away */
    tap_text("Ja");
    sim_nfc_place(SIM_NFC_NTAG215); /* NFC: a card at the back */
    scroll_to("NFC");
    tap_text("NFC");
    wait_contains("NTAG215 · UID 04A1B2C3D4E5F6", 6000);
    sim_nfc_place(SIM_NFC_NONE);
    wait_text("10 von 10 geprüft, 0 mit Fehler", 3000, true);
    shot(); /* 60 device test: all checked */
    /* Taps as a panel with a mirrored X axis would report them. */
    scroll_to("Touch");
    tap_text("Touch");
    pump(300);
    tap(420, 60);
    tap(60, 60);
    tap(420, 740);
    wait_text("X gespiegelt", 3000, true);
    back_home();
    /* Refresh mode in the settings: full refreshes only, then back. */
    tap_text("Einstellungen");
    tap_text("Nur voll");
    settle();
    if (mc_display_get_mode() != MC_DISPLAY_MODE_FULL) {
        fprintf(stderr, "demo: refresh mode not switched to full only\n");
        s_demo_failed = true;
    }
    mc_display_get_stats(&st);
    if (st.partial_since_full != 0) {
        fprintf(stderr, "demo: partial refresh in the mode \"full only\"\n");
        s_demo_failed = true;
    }
    tap_text("Ausschnitt");
    settle();
    if (mc_display_get_mode() != MC_DISPLAY_MODE_WINDOW) {
        fprintf(stderr, "demo: refresh mode not switched back\n");
        s_demo_failed = true;
    }
    back_home();
    printf("device test: done\n");

    /* Meshtastic instead of MeshCore: installed from the store (MeshCore goes,
     * keeping its data), then chats with the Meshtastic echo partner. */
    tap_text("Store");
    tap_text("Meshtastic");
    shot(); /* 61 Meshtastic in the store */
    tap_text("Installieren");
    confirm_install();
    back_home();
    settle();
    shot(); /* 62 home with Meshtastic instead of MeshCore */
    tap_text("Meshtastic");
    /* our NodeInfo goes out 5 s after the start; the echo answers and greets */
    wait_text("Knoten (1)", 20000, false);
    wait_contains("willkommen", 10000);
    settle();
    shot(); /* 63 Meshtastic: chats */
    tap_text("LongFast");
    tap_text("Nachricht an alle");
    type("moin moos\n");
    wait_contains("weitergegeben", 15000); /* the echo passed it on */
    shot(); /* 64 the public channel */
    tap_text("← Chats");
    tap_text("Knoten (1)");
    shot(); /* 65 nodes */
    tap_text("Moos-Echo");
    tap_text("Traceroute");
    wait_text("Hin:", 20000, true);
    scroll_to("Antwort nach");
    shot(); /* 66 node details with the traceroute */
    scroll_to("Nachricht schreiben");
    tap_text("Nachricht schreiben");
    tap_text("Nachricht");
    type("hallo echo\n");
    wait_text("Echo: hallo echo", 20000, false);
    wait_contains("zugestellt", 10000);
    shot(); /* 67 direct chat, end-to-end encrypted */
    tap_text("hallo echo");
    shot(); /* 68 message details */
    tap_text("← Zurück");
    tap_text("Nachricht");
    for (int i = 0; i < 10; i++) {
        type("eine lange nachricht ");
    }
    type("\n");
    wait_contains("Zu lang: 210 von höchstens 200", 3000);
    tap_text("← Chats");
    tap_text("Kanal hinzufügen");
    tap_text("Name (bis");
    type("moos\n");
    wait_text("Mit der Meshtastic-App scannen", 3000, true);
    shot(); /* 69 a new channel, shared as QR code */
    back_home();
    tap_text("Meshtastic");
    tap_text("Einstellungen");
    scroll_to("Pakete anderer weiterleiten");
    shot(); /* 70 settings: preset, relaying, hops */
    tap_text("Voreinstellung");
    tap_text("MediumFast");
    wait_contains("Neu: MediumFast", 3000);
    mc_radio_config_t rc;
    mc_radio_get_config(&rc);
    if (rc.sf != 9 || rc.sync_word != MC_RADIO_SYNC_MESHTASTIC) {
        fprintf(stderr, "demo: the preset did not move the radio\n");
        s_demo_failed = true;
    }
    tap_text("Voreinstellung");
    shot(); /* 71 presets */
    tap_text("LongFast");
    back_home();
    printf("meshtastic: done\n");
    /* NFC: the simulated NTAG215 (a text and a link, the link as a QR code)
     * and its memory, a MIFARE Classic whose last sector has another key; a
     * text written to an ICODE SLIX and read back; a contact emulated as a tag
     * that a simulated phone reads. */
    sim_nfc_place(SIM_NFC_NTAG215);
    tap_text("NFC");
    shot(); /* 72 NFC: start */
    tap_text("Karte lesen");
    wait_text("NTAG215", 5000, false);
    wait_contains("Hallo aus dem Moos", 3000);
    shot(); /* 73 a card with a text and a link */
    tap_text("Link");
    wait_text("Mit der Kamera", 3000, false);
    shot(); /* 74 the link as a QR code */
    tap_text("Zurück");
    tap_text("Speicher ansehen");
    wait_text("Block 4", 3000, false);
    shot(); /* 75 memory of the NTAG215 */
    tap_text("Block 2"); /* lock bytes: protected */
    wait_contains("ist geschützt", 3000);
    tap_text("Zurück");
    sim_nfc_place(SIM_NFC_CLASSIC_1K);
    tap_text("Andere Karte lesen");
    wait_text("MIFARE Classic 1K", 5000, false);
    tap_text("Speicher ansehen");
    wait_contains("Moos-Mitglied 42", 3000);
    for (int i = 0; i < 3; i++) {
        tap_text("Nächste →");
    }
    wait_contains("kein Zugriff", 3000);
    scroll_to("Block 60");
    shot(); /* 76 MIFARE Classic: the last sector needs another key */
    tap_text("Zurück");
    tap_text("Zurück");
    sim_nfc_place(SIM_NFC_ICODE_SLIX);
    tap_text("Auf Karte schreiben");
    tap_text("Text eingeben");
    type("moos auf dem stein und flechten an der rinde der alten eiche\n"); /* wraps: a text area */
    shot(); /* 77 writing a text */
    tap_text("Schreiben");
    wait_text("Geschrieben auf ICODE SLIX.", 5000, false);
    shot(); /* 78 written */
    {
        uint8_t m[128];
        int n = sim_nfc_tag_ndef(SIM_NFC_ICODE_SLIX, m, sizeof(m));
        if (n < 0 || !has_bytes(m, n, "moos auf dem stein und flechten an der rinde der alten eiche")) {
            fprintf(stderr, "demo: the text is not on the tag\n");
            s_demo_failed = true;
        }
    }
    tap_text("Zurück");
    tap_text("Zurück");
    tap_text("Karte lesen");
    wait_contains("moos auf dem stein", 5000);
    tap_text("Zurück");
    sim_nfc_place(SIM_NFC_NONE);
    tap_text("Karte nachahmen");
    tap_text("Kontakt");
    tap_text("Name");
    type("flechte\n");
    shot(); /* 79 emulating a contact: the form */
    tap_text("Starten");
    wait_text("Wartet auf ein Telefon", 3000, false);
    {
        uint8_t m[MC_NFC_EMU_NDEF_MAX];
        int n = sim_nfc_phone_read(m, sizeof(m));
        if (n < 0 || !has_bytes(m, n, "FN:flechte")) {
            fprintf(stderr, "demo: the phone did not read the contact\n");
            s_demo_failed = true;
        }
    }
    wait_contains("1-mal gelesen", 5000);
    shot(); /* 80 emulating, read once */
    tap_text("Beenden");
    mc_nfc_emu_status_t es;
    mc_nfc_emulate_status(&es);
    if (es.state != MC_NFC_EMU_OFF) {
        fprintf(stderr, "demo: the emulation did not stop\n");
        s_demo_failed = true;
    }
    back_home();
    printf("nfc: done\n");

    /* Alarms: weekdays in the editor, snoozing a ringing one. */
    tap_text("Uhr");
    tap_text("Neue Weckzeit");
    kb_press("1#"); /* digits are on the symbol layer */
    kb_press("6");
    kb_press("4");
    kb_press("5");
    kb_press(LV_SYMBOL_OK);
    tap_text("6:45");
    tap_text("Mo–Fr");
    shot(); /* 81 alarm editor, Monday to Friday */
    mc_alarm_t a;
    if (mc_alarm_get(0, &a) != MC_OK || !a.used || a.hour != 6 || a.minute != 45 || a.days != 0x1F) {
        fprintf(stderr, "demo: alarm not set to 6:45 Mon-Fri\n");
        s_demo_failed = true;
    }
    tap_text("Fertig");
    shot(); /* 82 list of alarms */
    back_home();
    mc_alarm_timer_start(1);
    for (int i = 0; i < 300 && !mc_alarm_ringing(); i++) {
        SDL_Delay(10);
    }
    pump(600);
    shot(); /* 83 it rings, with snooze */
    tap_text("Schlummern");
    settle();
    if (mc_alarm_ringing() || !mc_alarm_snooze_left_s()) {
        fprintf(stderr, "demo: not snoozed\n");
        s_demo_failed = true;
    }
    shot(); /* 84 home: snoozing */

    /* gate ABI 0.21: the store's search, MeshCore back (Meshtastic goes, its
     * data stays), a channel with its own scope (home is showing) */
    tap_text("Store");
    tap_text("Suchen");
    type("funk\n");
    wait_text("Funkbuch", 3000, false);
    shot(); /* 85 store: search and categories */
    tap_text("Alle");
    settle();
    tap_text("MeshCore");
    tap_text("Installieren");
    confirm_install();
    back_home();
    settle();
    tap_text("MeshCore"); /* removed with its data at picture 39: the channel again */
    tap_text("Kanal hinzufügen");
    tap_text("#name");
    type("#moos-test\n");
    wait_contains("#moos-test", 3000);
    tap_text("#moos-test");
    scroll_to("Bereich (Region)");
    tap_text("eigener");
    tap_text("Bereich, z. B.");
    type("de-he\n");
    scroll_to("Floods dieses Kanals tragen");
    shot(); /* 86 channel settings: own scope */
    back_home();

    /* gate ABI 0.22: setting the time in the settings, then back to the PC clock */
    tap_text("Einstellungen");
    tap_text("TT.MM.JJJJ HH:MM");
    type("24.12.2026 18:30\n");
    wait_contains("Uhrzeit gestellt", 3000);
    wait_contains("24.12.2026, 18:3", 3000);
    shot(); /* 87 settings: date and time set */
    mc_clock_set_epoch((uint32_t)time(NULL));
    back_home();

    /* The card taken out and put back while the OS runs: its apps go and come. */
    sim_sd_change(false);
    if (mc_pkg_find("org.mosscode.counter", &(mc_pkg_info_t){0}) == MC_OK) {
        fprintf(stderr, "demo: the counter stayed without the card\n");
        s_demo_failed = true;
    }
    sim_sd_change(true);
    if (mc_pkg_find("org.mosscode.counter", &(mc_pkg_info_t){0}) != MC_OK) {
        fprintf(stderr, "demo: the counter did not come back with the card\n");
        s_demo_failed = true;
    }
    wait_text("Zähler", 3000, false);

    /* gate ABI 0.23: WLAN (simulated networks), an OS update and the catalog
     * from the "network" of the demo (file:// next to the card) */
    char net[600], url[700];
    snprintf(url, sizeof(url), "%s/../demo-net", s_sd_dir);
    if (!realpath(url, net)) {
        fprintf(stderr, "demo: no demo-net next to the card\n");
        s_demo_failed = true;
        return;
    }
    snprintf(url, sizeof(url), "file://%s/os.json", net);
    mc_ota_set_url(url);
    snprintf(url, sizeof(url), "file://%s", net);
    mc_pkg_store_set_url(url);
    tap_text("Einstellungen");
    tap_text("WLAN und Updates");
    tap_text("Netze suchen");
    wait_text("Moos-WLAN", 3000, true);
    tap_text("Moos-WLAN");
    tap_text("Passwort");
    type("moosmoos\n");
    wait_contains("Verbunden mit Moos-WLAN", 3000);
    shot(); /* 88 WLAN joined */
    tap_text("Nach Updates suchen");
    wait_contains("Mosscode 9.0.0 ist da", 3000);
    shot(); /* 89 an OS update is there */
    tap_text("Installieren");
    wait_contains("9.0.0 ist installiert", 5000);
    shot(); /* 90 the update is installed */
    tap_text("Zurück zu den Einstellungen");
    wait_text("Einstellungen", 3000, false);
    back_home();
    tap_text("Store");
    scroll_to("Katalog aus dem Netz laden");
    tap_text("Katalog aus dem Netz laden");
    wait_contains("Katalog aus dem Netz geladen", 5000);
    shot(); /* 91 store: catalog from the network */
    back_home();
    mc_pkg_store_set_url(NULL);
    mc_ota_set_url(NULL);
    mc_net_set_enabled(false);

    /* Pausing: an app without BACKGROUND stays where it was when it is left */
    mc_shell_set_paused_max(MC_SHELL_PAUSED_MAX);
    tap_text("Einstellungen");
    tap_text("WLAN und Updates");
    wait_text("Nach Updates suchen", 3000, false);
    back_home();
    if (mc_shell_paused_count() != 1) {
        fprintf(stderr, "demo: the settings were not paused\n");
        s_demo_failed = true;
    }
    tap_text("Einstellungen");
    wait_text("Nach Updates suchen", 3000, true); /* the same page again */
    shot(); /* 92 settings paused and back on their sub-page */
    tap_text("Zurück zu den Einstellungen");
    back_home();
    mc_shell_end_paused("os.mosscode.settings", 4000);
    mc_shell_set_paused_max(0);
    printf("alarm: done\n");
    printf("foreground: %s, running: %u\n", mc_shell_foreground() ? mc_shell_foreground() : "home",
           (unsigned)mc_shell_running_count());
}

/* Home screen and every built-in app once: pictures to judge texts and layouts. */
static void run_tour(void)
{
    static const char *const apps[] = {"os.mosscode.settings", "os.mosscode.clock", "os.mosscode.hello",
                                       "os.mosscode.notes",    "os.mosscode.store", "os.mosscode.meshcore",
                                       "os.mosscode.reader",   "os.mosscode.nfc"};
    settle();
    shot();
    for (size_t i = 0; i < sizeof(apps) / sizeof(apps[0]); i++) {
        if (mc_shell_open(apps[i]) != MC_OK) {
            fprintf(stderr, "tour: %s not opened\n", apps[i]);
            s_demo_failed = true;
            continue;
        }
        pump(600);
        settle();
        shot();
        back_home();
    }
}

static void run_interactive(void)
{
    uint32_t wait = 0;
    for (;;) {
        SDL_Event ev;
        if (SDL_WaitEventTimeout(&ev, (int)(wait < 50 ? wait : 50))) {
            switch (ev.type) {
            case SDL_QUIT:
                return;
            case SDL_WINDOWEVENT:
                sim_panel_present(&s_panel);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (sim_wake()) {
                    break; /* the click only wakes the device */
                }
                /* fall through */
            case SDL_MOUSEBUTTONUP:
                mc_display_pointer(ev.button.x, ev.button.y, ev.type == SDL_MOUSEBUTTONDOWN);
                break;
            case SDL_MOUSEMOTION:
                mc_display_pointer(ev.motion.x, ev.motion.y, (ev.motion.state & SDL_BUTTON_LMASK) != 0);
                break;
            case SDL_KEYUP:
                if (ev.key.keysym.sym == SDLK_k) {
                    atomic_store(&s_key_down, 0);
                }
                break;
            case SDL_KEYDOWN:
                if (ev.key.keysym.sym == SDLK_k && !ev.key.repeat) {
                    atomic_store(&s_key_down, 1); /* the device's key: short = standby, 2 s = off */
                }
                if (ev.key.keysym.sym == SDLK_q || ev.key.keysym.sym == SDLK_ESCAPE) {
                    sim_wake();
                    return;
                }
                if (sim_wake()) {
                    break; /* any key wakes the device, like its buttons */
                }
                if (ev.key.keysym.sym == SDLK_s) {
                    mc_power_sleep_now();
                }
                if (ev.key.keysym.sym == SDLK_1) {
                    mc_shell_open(app_clock_manifest.id);
                } else if (ev.key.keysym.sym == SDLK_r) {
                    s_panel.frames = !s_panel.frames;
                    sim_panel_present(&s_panel);
                } else if (ev.key.keysym.sym == SDLK_n) {
                    sim_nfc_next();
                    static const char *const names[] = {"NTAG215", "MIFARE Classic 1K", "ICODE SLIX"};
                    int t = sim_nfc_placed();
                    printf("NFC: %s\n", t == SIM_NFC_NONE ? "no tag" : names[t]);
                } else if (ev.key.keysym.sym == SDLK_c) {
                    sim_sd_change(!mc_fs_mounted("sd"));
                } else if (ev.key.keysym.sym == SDLK_p) {
                    uint8_t msg[MC_NFC_EMU_NDEF_MAX];
                    int n = sim_nfc_phone_read(msg, sizeof(msg));
                    printf("NFC: phone %s\n", n < 0 ? "finds nothing" : "read the emulated tag");
                } else if (ev.key.keysym.sym == SDLK_f) {
                    mc_display_ui_lock();
                    mc_display_flush(true, NULL);
                    mc_display_ui_unlock();
                }
                break;
            default:
                break;
            }
        }
        wait = mc_display_ui_step();
        sim_panel_poll(&s_panel);
        update_title();
    }
}

int main(int argc, char **argv)
{
    int scale = 100, monitor_ppi = 0;
    bool demo = false, headless = false, real_size = false, tour = false;
    bool devmode = false;
    const char *store_url = NULL, *ota_url = NULL;
    const char *open_id = NULL;
    const char *lang = NULL;
    const char *shot = NULL, *sd = NULL, *flash = NULL, *key_file = NULL, *epd_ms = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            scale = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--real-size") == 0) {
            real_size = true;
        } else if (strcmp(argv[i], "--monitor-ppi") == 0 && i + 1 < argc) {
            monitor_ppi = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--demo") == 0) {
            demo = true;
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            lang = argv[++i];
        } else if (strcmp(argv[i], "--store-url") == 0 && i + 1 < argc) {
            store_url = argv[++i];
        } else if (strcmp(argv[i], "--ota-url") == 0 && i + 1 < argc) {
            ota_url = argv[++i];
        } else if (strcmp(argv[i], "--devmode") == 0) {
            devmode = true;
        } else if (strcmp(argv[i], "--open") == 0 && i + 1 < argc) {
            open_id = argv[++i];
        } else if (strcmp(argv[i], "--tour") == 0) {
            tour = true;
        } else if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--clean") == 0) {
            s_clean = true;
        } else if (strcmp(argv[i], "--shots") == 0 && i + 1 < argc) {
            s_shots = argv[++i];
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--epd-ms") == 0 && i + 1 < argc) {
            epd_ms = argv[++i];
        } else if (strcmp(argv[i], "--sd") == 0 && i + 1 < argc) {
            sd = argv[++i];
        } else if (strcmp(argv[i], "--flash") == 0 && i + 1 < argc) {
            flash = argv[++i];
        } else if (strcmp(argv[i], "--catalog-key") == 0 && i + 1 < argc) {
            key_file = argv[++i];
        } else {
            fprintf(stderr, "usage: %s [--scale P] [--real-size] [--monitor-ppi N] [--demo] [--tour] [--lang CODE] [--devmode] [--open ID] [--store-url URL] [--ota-url URL] [--headless] [--screenshot FILE.bmp] [--shots DIR] [--clean] [--epd-ms P,F] [--sd DIR] [--flash DIR] [--catalog-key FILE]\n", argv[0]);
            return 2;
        }
    }
    if (headless && !demo && !tour && !open_id) {
        fprintf(stderr, "--headless needs --demo, --tour or --open\n");
        return 2;
    }

    if (SDL_Init(headless ? 0 : SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    int win_w = MC_DISPLAY_W * (scale > 0 ? scale : 100) / 100;
    if (real_size && !headless) {
        if (monitor_ppi <= 0) {
            float hdpi = 0;
            monitor_ppi = SDL_GetDisplayDPI(0, NULL, &hdpi, NULL) == 0 && hdpi > 0 ? (int)hdpi : 96;
        }
        win_w = MC_DISPLAY_W * monitor_ppi / PANEL_PPI;
        printf("real size: window %d px wide (monitor %d ppi, panel %d ppi)\n", win_w, monitor_ppi, PANEL_PPI);
    }
    if (sim_panel_open(&s_panel, win_w, headless) != MC_OK) {
        fprintf(stderr, "cannot open panel: %s\n", SDL_GetError());
        return 1;
    }
    /* Refresh times like the PaperMono, so the UI can be judged; the demo
     * runs without them unless asked. */
    s_panel.partial_ms = demo || tour ? 0 : 400;
    s_panel.full_ms = demo || tour ? 0 : 2000;
    if (epd_ms && sscanf(epd_ms, "%d,%d", &s_panel.partial_ms, &s_panel.full_ms) != 2) {
        fprintf(stderr, "--epd-ms expects PARTIAL,FULL in milliseconds\n");
        return 2;
    }

    /* Like the PaperMono: partial refreshes are black and white only. */
    const mc_display_panel_t panel = {.ctx = &s_panel, .refresh = sim_panel_refresh, .partial_gray = false};
    const mc_frontlight_backend_t light = {.ctx = &s_panel, .apply = sim_panel_frontlight};
    static uint8_t key[1][32];
    size_t key_count = 0;
    if (key_file) {
        char hex[80] = "";
        FILE *f = fopen(key_file, "r");
        if (!f || !fgets(hex, sizeof(hex), f)) {
            fprintf(stderr, "cannot read %s\n", key_file);
            return 2;
        }
        fclose(f);
        hex[strcspn(hex, "\r\n ")] = '\0';
        if (mc_hex_decode(hex, key[0], 32) != MC_OK) {
            fprintf(stderr, "%s: expected 64 hex digits\n", key_file);
            return 2;
        }
        key_count = 1;
    }
    if (sd) {
        snprintf(s_sd_dir, sizeof(s_sd_dir), "%s", sd);
    }
    if (sd && mc_fs_mount("sd", sd) != MC_OK) {
        fprintf(stderr, "cannot use %s as SD card\n", sd);
        return 2;
    }
    if (flash && mc_fs_mount("flash", flash) != MC_OK) {
        fprintf(stderr, "cannot use %s as flash storage\n", flash);
        return 2;
    }
    s_wake_lock = SDL_CreateMutex();
    s_wake_cond = SDL_CreateCond();
    const mc_power_backend_t power = {
        .sleep = sim_sleep,
        .battery_mv = sim_battery_mv,
        .charging = sim_charging,
        .power_off = sim_power_off,
        .key_down = sim_key_down};
    const mc_alarm_backend_t buzzer = {.ring = sim_ring};
    static mc_radio_backend_t radio;
    bool have_radio = sim_radio_backend(&radio);
    static mc_nfc_backend_t nfc;
    sim_nfc_backend(&nfc);
    const mc_board_t board = {.panel = &panel,
                              .frontlight = &light,
                              .power = &power,
                              .alarm = &buzzer,
                              .radio = have_radio ? &radio : NULL,
                              .nfc = &nfc,
                              .catalog_keys = key,
                              .catalog_key_count = key_count};
    mc_boot(&board);
    if (!mc_display_ready()) {
        fprintf(stderr, "display did not start\n");
        return 1;
    }

    if (lang && mc_lang_set(lang) != MC_OK) {
        fprintf(stderr, "language %s not available\n", lang);
        return 2;
    }
    if ((store_url && mc_pkg_store_set_url(store_url) != MC_OK) || (ota_url && mc_ota_set_url(ota_url) != MC_OK)) {
        fprintf(stderr, "address not usable\n");
        return 2;
    }
    if (devmode && mc_pkg_set_dev_mode(true) != MC_OK) {
        fprintf(stderr, "developer mode could not be switched on\n");
        return 2;
    }
    if (open_id && mc_shell_open(open_id) != MC_OK) {
        fprintf(stderr, "app %s not found (on the card in /apps/%s?)\n", open_id, open_id);
        return 2;
    }
    if (open_id && headless && !demo && !tour) {
        settle(); /* the app built its page: take the picture below and end */
    } else if (demo) {
        run_demo(headless);
    } else if (tour) {
        run_tour();
    } else {
        run_interactive();
    }

    int rc = s_demo_failed ? 1 : 0;
    mc_display_refresh_idle(10000);
    if (shot && sim_panel_save_bmp(&s_panel, shot, !s_clean) != MC_OK) {
        fprintf(stderr, "cannot save %s\n", shot);
        rc = 1;
    }
    mc_tasks_wait_idle(2000);
    sim_panel_close(&s_panel);
    SDL_Quit();
    return rc;
}
