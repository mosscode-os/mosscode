/*
 * Mosscode simulator: runs the OS boot on the PC with an SDL window as the
 * E-paper panel and the mouse as touch. Colored frames show which refresh
 * the planner chose: green = fast partial, blue = gray partial, red = full.
 *
 * Mouse: tap apps, the bell (marks notifications read) and the arrow in the
 * status bar (back home). Keys: 1 = open the clock, f = full refresh,
 * r = colored refresh frames on/off, s = standby (a click wakes it up),
 * q/Esc = quit.
 *
 * Options: --scale P  window size in percent of 480x800 (default 100)
 *          --real-size  show the panel at its physical size (3.97", 235 ppi)
 *          --monitor-ppi N  pixel density of the monitor for --real-size
 *                     (default: asked from SDL, else 96)
 *          --demo     run a scripted sequence
 *          --headless no window (with --demo)
 *          --screenshot FILE.bmp  save the panel at the end
 *          --shots DIR  save numbered pictures at the steps of the demo
 *          --clean    pictures without the colored refresh frames
 *          --epd-ms P,F  duration of a partial and a full refresh in ms
 *                     (default 400,2000; with --demo 0,0)
 *          --sd DIR   use the directory DIR as microSD card (/sd)
 *          --catalog-key FILE  trust the catalog key in FILE (64 hex digits,
 *                     as written by "spore keygen")
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_clock.h"
#include "app_hello.h"
#include "mc_alarm.h"
#include "mc_boot.h"
#include "mc_crypto.h"
#include "mc_display.h"
#include "mc_fs.h"
#include "mc_power.h"
#include "mc_shell.h"
#include "mc_tasks.h"
#include "sdl_panel.h"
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

/* Runs LVGL for @p ms milliseconds and prints the refreshes it caused. */
static void pump(int ms)
{
    mc_display_stats_t before, after;
    mc_display_get_stats(&before);
    for (int t = 0; t < ms; t += 20) {
        mc_display_ui_step();
        sim_panel_poll(&s_panel);
        SDL_Delay(20);
    }
    mc_display_refresh_idle(10000); /* the refreshes run in their own task */
    sim_panel_poll(&s_panel);
    mc_display_get_stats(&after);
    for (uint32_t i = before.full; i < after.full; i++) printf("refresh: full\n");
    for (uint32_t i = before.gray; i < after.gray; i++) printf("refresh: gray\n");
    for (uint32_t i = before.fast; i < after.fast; i++) printf("refresh: fast\n");
    update_title();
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

/* Simulated finger tap at panel coordinates. */
static void tap(int x, int y)
{
    mc_display_pointer(x, y, true);
    pump(120);
    mc_display_pointer(x, y, false);
    pump(400);
}

/* Finger from (x, y0) to (x, y1): scrolls the page. */
static void swipe(int x, int y0, int y1)
{
    mc_display_pointer(x, y0, true);
    pump(60);
    for (int i = 1; i <= 10; i++) {
        mc_display_pointer(x, y0 + (y1 - y0) * i / 10, true);
        pump(30);
    }
    mc_display_pointer(x, y1, false);
    pump(600);
}

/* Layout positions of the demo (480 x 800 panel). */
enum {
    BACK_X = 60, BACK_Y = 24,
    TILE1_X = 122, TILE2_X = 350, TILE_ROW1_Y = 134, TILE_ROW2_Y = 290, /* Uhr, Hallo / Notizen, Einstellungen */
    CLOCK_SECONDS_Y = 233,
    SET_LIGHT_Y = 112, SET_SLIDER_Y = 204,
    HELLO_SWITCH_Y = 154, HELLO_SEND_Y = 196,
    NOTES_INPUT_Y = 132, NOTES_FIRST_ITEM_Y = 230,
    TILE_ROW3_Y = 446, /* Store / Zähler (WebAssembly, from the store) */
    COUNTER_PLUS_Y = 250, COUNTER_RESET_Y = 370,
    STORE_FIRST_ITEM_Y = 190, STORE_INSTALL_Y = 321, STORE_CONFIRM_Y = 211, STORE_DETAIL_BACK_Y = 560,
    STORE_SECOND_ITEM_Y = 250, STORE_READER_INSTALL_Y = 373, STORE_READER_CONFIRM_Y = 237, TILE_ROW4_Y = 602, /* Leser */
    READER_FIRST_BOOK_Y = 140,
    MC_SETTINGS_Y = 376, MC_ADVERT_Y = 230, MC_SETTINGS_BACK_Y = 550, MC_CONTACTS_Y = 226,
    MC_FIRST_CONTACT_Y = 306, MC_WRITE_Y = 414, MC_INPUT_Y = 180, MC_FIRST_MSG_Y = 186, MC_MSG_BACK_Y = 288,
    MC_CHAT_BACK_Y = 356, MC_ADD_Y = 326, MC_ADD_INPUT_Y = 125, MC_CHANNEL_SETTINGS_Y = 340,
    STORE_THIRD_ITEM_Y = 310, STORE_RADIOLOG_INSTALL_Y = 373, STORE_RADIOLOG_CONFIRM_Y = 237,
    TILE_ROW5_Y = 720, /* Funkbuch */
};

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

static void type(const char *text)
{
    for (const char *c = text; *c; c++) {
        for (size_t k = 0; k < sizeof(KEYS) / sizeof(KEYS[0]); k++) {
            if (KEYS[k].c == *c) {
                tap(KEYS[k].x, KEYS[k].y);
                break;
            }
        }
    }
}

static void run_demo(bool headless)
{
    (void)headless;
    mc_power_set_idle_timeout_s(0); /* the demo never goes to standby by itself */
    pump(400);
    shot(); /* 1 home */

    tap(TILE1_X, TILE_ROW1_Y); /* Uhr */
    shot(); /* 2 clock */
    tap(420, CLOCK_SECONDS_Y); /* seconds on */
    pump(2200);
    shot(); /* 3 clock with seconds */
    tap(BACK_X, BACK_Y);

    tap(TILE2_X, TILE_ROW1_Y); /* Hallo */
    for (int i = 0; i < 3; i++) {
        tap(240, HELLO_SEND_Y);
    }
    shot(); /* 4 hello */
    tap(BACK_X, BACK_Y);

    tap(TILE1_X, TILE_ROW2_Y); /* Notizen */
    tap(240, NOTES_INPUT_Y);
    type("milch\n");
    tap(240, NOTES_INPUT_Y);
    type("brot");
    shot(); /* 5 notes with keyboard */
    type("\n");
    tap(240, NOTES_INPUT_Y);
    type("moos giessen\n");
    tap(240, NOTES_FIRST_ITEM_Y + 64); /* tick off "brot" */
    shot(); /* 6 notes */
    tap(BACK_X, BACK_Y);

    tap(TILE1_X, TILE_ROW3_Y); /* Store */
    shot(); /* 7 store */
    tap(240, STORE_FIRST_ITEM_Y); /* Zähler */
    shot(); /* 8 details */
    tap(240, STORE_INSTALL_Y);
    shot(); /* 9 rights */
    tap(240, STORE_CONFIRM_Y);
    mc_tasks_sleep_ms(300);
    pump(400);
    shot(); /* 10 installed */
    tap(BACK_X, BACK_Y);

    tap(TILE1_X, TILE_ROW4_Y); /* Zähler, a WebAssembly app from the card */
    for (int i = 0; i < 12; i++) {
        tap(240, COUNTER_PLUS_Y);
    }
    shot(); /* 11 counter */
    tap(BACK_X, BACK_Y);

    tap(TILE1_X, TILE_ROW3_Y); /* Store again: the reader */
    tap(240, STORE_THIRD_ITEM_Y);  /* sorted by id: counter, radiolog, reader */
    shot(); /* 12 reader details */
    tap(240, STORE_READER_INSTALL_Y);
    shot(); /* 13 reader rights */
    tap(240, STORE_READER_CONFIRM_Y);
    mc_tasks_sleep_ms(300);
    pump(400);
    tap(BACK_X, BACK_Y);
    tap(TILE2_X, TILE_ROW4_Y); /* Leser */
    pump(400);
    shot(); /* 14 books */
    tap(240, READER_FIRST_BOOK_Y);
    pump(400);
    shot(); /* 15 first page */
    tap(400, 400); /* right side: next page */
    pump(400);
    shot(); /* 16 second page */
    tap(BACK_X, BACK_Y);

    tap(TILE2_X, TILE_ROW3_Y);     /* MeshCore */
    tap(240, MC_SETTINGS_Y);       /* Einstellungen */
    tap(240, MC_ADVERT_Y);         /* Bekannt machen (ganzes Netz) */
    pump(7000);                    /* the echo partner answers with its advert */
    tap(240, MC_SETTINGS_BACK_Y);  /* "← Chats" */
    tap(240, MC_CONTACTS_Y);       /* Kontakte */
    shot(); /* 17 MeshCore: contacts */
    tap(240, MC_FIRST_CONTACT_Y);
    pump(400);
    shot(); /* 18 contact details */
    tap(240, MC_WRITE_Y);          /* Nachricht schreiben */
    pump(400);
    tap(240, MC_INPUT_Y);
    type("hallo moos\n");
    pump(6000);                    /* sent, confirmed, echo back */
    shot(); /* 19 chat */
    tap(240, MC_FIRST_MSG_Y);      /* own message: details */
    pump(400);
    shot(); /* 20 message details */
    tap(240, MC_MSG_BACK_Y);       /* "← Zurück" */
    tap(240, MC_CHAT_BACK_Y);      /* "← Chats" */
    pump(400);
    shot(); /* 21 chats */
    tap(240, MC_ADD_Y);            /* Kanal hinzufügen */
    tap(240, MC_ADD_INPUT_Y);
    type("moos\n");                 /* a new private channel */
    pump(400);
    tap(240, MC_CHANNEL_SETTINGS_Y);
    pump(400);
    shot(); /* 22 channel settings with its key */
    tap(BACK_X, BACK_Y);

    tap(TILE1_X, TILE_ROW3_Y); /* Store: the radio log uses the mesh imports */
    tap(240, STORE_SECOND_ITEM_Y);
    shot(); /* 23 radiolog details */
    tap(240, STORE_RADIOLOG_INSTALL_Y);
    shot(); /* 24 radiolog rights */
    tap(240, STORE_RADIOLOG_CONFIRM_Y);
    mc_tasks_wait_idle(1000);
    tap(BACK_X, BACK_Y);
    pump(400);
    shot(); /* 25 home with Funkbuch */
    tap(TILE1_X, TILE_ROW5_Y);
    pump(2500);
    shot(); /* 26 Funkbuch */
    tap(BACK_X, BACK_Y);

    tap(TILE2_X, TILE_ROW2_Y); /* Einstellungen */
    tap(420, SET_LIGHT_Y);     /* light on */
    tap(360, SET_SLIDER_Y);    /* brightness ~75 % */
    sim_panel_poll(&s_panel);
    shot(); /* 27 settings with frontlight */
    swipe(240, 700, 320);
    sim_panel_poll(&s_panel);
    shot(); /* 28 settings: radio */
    tap(BACK_X, BACK_Y);
    mc_tasks_wait_idle(1000);
    pump(400);
    shot(); /* 29 home with notifications and frontlight */

    mc_power_sleep_now();
    for (int i = 0; i < 200 && !mc_power_sleeping(); i++) {
        SDL_Delay(10);
    }
    pump(400);
    shot(); /* 30 standby */
    sim_wake();
    for (int i = 0; i < 200 && mc_power_sleeping(); i++) {
        SDL_Delay(10);
    }
    pump(400);

    mc_alarm_timer_start(1); /* as if set in the clock app */
    for (int i = 0; i < 300 && !mc_alarm_ringing(); i++) {
        SDL_Delay(10);
    }
    pump(600);
    shot(); /* 31 timer rings */
    tap(240, 400); /* tap: stop */
    pump(400);
    printf("ringing: %s\n", mc_alarm_ringing() ? "yes" : "no");
    printf("foreground: %s, running: %u\n", mc_shell_foreground() ? mc_shell_foreground() : "home",
           (unsigned)mc_shell_running_count());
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
            case SDL_KEYDOWN:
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
    bool demo = false, headless = false, real_size = false;
    const char *shot = NULL, *sd = NULL, *key_file = NULL, *epd_ms = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            scale = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--real-size") == 0) {
            real_size = true;
        } else if (strcmp(argv[i], "--monitor-ppi") == 0 && i + 1 < argc) {
            monitor_ppi = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--demo") == 0) {
            demo = true;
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
        } else if (strcmp(argv[i], "--catalog-key") == 0 && i + 1 < argc) {
            key_file = argv[++i];
        } else {
            fprintf(stderr, "usage: %s [--scale P] [--real-size] [--monitor-ppi N] [--demo] [--headless] [--screenshot FILE.bmp] [--shots DIR] [--clean] [--epd-ms P,F] [--sd DIR] [--catalog-key FILE]\n", argv[0]);
            return 2;
        }
    }
    if (headless && !demo) {
        fprintf(stderr, "--headless needs --demo\n");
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
    s_panel.partial_ms = demo ? 0 : 400;
    s_panel.full_ms = demo ? 0 : 2000;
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
    if (sd && mc_fs_mount("sd", sd) != MC_OK) {
        fprintf(stderr, "cannot use %s as SD card\n", sd);
        return 2;
    }
    s_wake_lock = SDL_CreateMutex();
    s_wake_cond = SDL_CreateCond();
    const mc_power_backend_t power = {.sleep = sim_sleep, .battery_mv = sim_battery_mv, .charging = sim_charging};
    const mc_alarm_backend_t buzzer = {.ring = sim_ring};
    static mc_radio_backend_t radio;
    bool have_radio = sim_radio_backend(&radio);
    const mc_board_t board = {.panel = &panel,
                              .frontlight = &light,
                              .power = &power,
                              .alarm = &buzzer,
                              .radio = have_radio ? &radio : NULL,
                              .catalog_keys = key,
                              .catalog_key_count = key_count};
    mc_boot(&board);
    if (!mc_display_ready()) {
        fprintf(stderr, "display did not start\n");
        return 1;
    }

    if (demo) {
        run_demo(headless);
    } else {
        run_interactive();
    }

    int rc = 0;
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
