/*
 * Mosscode simulator: runs the OS boot on the PC with an SDL window as the
 * E-paper panel and the mouse as touch. Colored frames show which refresh
 * the planner chose: green = fast partial, blue = gray partial, red = full.
 *
 * Mouse: tap apps and the bell (marks notifications read). Keys: 1 = start
 * the greeting app, f = full refresh, q/Esc = quit.
 *
 * Options: --scale N (window size in half steps, default 2 = 480x800)
 *          --demo     run a scripted sequence
 *          --headless no window (with --demo)
 *          --screenshot FILE.bmp  save the panel at the end
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_hello.h"
#include "mc_boot.h"
#include "mc_display.h"
#include "mc_shell.h"
#include "mc_tasks.h"
#include "sdl_panel.h"

static sim_panel_t s_panel;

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
        SDL_Delay(20);
    }
    mc_display_get_stats(&after);
    for (uint32_t i = before.full; i < after.full; i++) printf("refresh: full\n");
    for (uint32_t i = before.gray; i < after.gray; i++) printf("refresh: gray\n");
    for (uint32_t i = before.fast; i < after.fast; i++) printf("refresh: fast\n");
    update_title();
}

static void run_demo(bool headless)
{
    pump(400); /* boot screen and the greeting of the first start */
    for (int i = 0; i < 3; i++) {
        if (!headless) {
            SDL_Delay(600);
        }
        mc_shell_launch(app_hello_manifest.id);
        mc_tasks_wait_idle(1000);
        pump(400);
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
            case SDL_MOUSEBUTTONUP:
                mc_display_pointer(ev.button.x, ev.button.y, ev.type == SDL_MOUSEBUTTONDOWN);
                break;
            case SDL_MOUSEMOTION:
                mc_display_pointer(ev.motion.x, ev.motion.y, (ev.motion.state & SDL_BUTTON_LMASK) != 0);
                break;
            case SDL_KEYDOWN:
                if (ev.key.keysym.sym == SDLK_q || ev.key.keysym.sym == SDLK_ESCAPE) {
                    return;
                }
                if (ev.key.keysym.sym == SDLK_1) {
                    mc_shell_launch(app_hello_manifest.id);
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
        update_title();
    }
}

int main(int argc, char **argv)
{
    int scale = 2;
    bool demo = false, headless = false;
    const char *shot = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            scale = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--demo") == 0) {
            demo = true;
        } else if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            shot = argv[++i];
        } else {
            fprintf(stderr, "usage: %s [--scale N] [--demo] [--headless] [--screenshot FILE.bmp]\n", argv[0]);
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
    if (sim_panel_open(&s_panel, scale, headless) != MC_OK) {
        fprintf(stderr, "cannot open panel: %s\n", SDL_GetError());
        return 1;
    }

    const mc_display_panel_t panel = {.ctx = &s_panel, .refresh = sim_panel_refresh};
    mc_boot(&panel);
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
    if (shot && sim_panel_save_bmp(&s_panel, shot, true) != MC_OK) {
        fprintf(stderr, "cannot save %s\n", shot);
        rc = 1;
    }
    mc_tasks_wait_idle(2000);
    sim_panel_close(&s_panel);
    SDL_Quit();
    return rc;
}
