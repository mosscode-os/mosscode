/*
 * Mosscode simulator: runs the OS boot on the PC with an SDL window as the
 * E-paper panel. Colored frames show which refresh the planner chose:
 * green = fast partial, blue = gray partial, red = full.
 *
 * Keys: 1 = toggle a checkbox (fast), 2 = gray picture (gray), f = full
 * refresh, c = clear page, q/Esc = quit.
 *
 * Options: --scale N (window size in half steps, default 2 = 480x800)
 *          --demo     run a scripted sequence
 *          --headless no window (with --demo)
 *          --screenshot FILE.bmp  save the panel at the end
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_boot.h"
#include "mc_display.h"
#include "mc_tasks.h"
#include "sdl_panel.h"

enum { BAR_H = 48, ROW_H = 80, ROWS = 8, BOX = 36 };

static sim_panel_t s_panel;
static bool s_checked[ROWS];
static int s_picture;

static void draw_list(void)
{
    for (int r = 0; r < ROWS; r++) {
        int y = BAR_H + r * ROW_H;
        mc_display_fill_rect((mc_rect_t){24, y + ROW_H - 2, MC_DISPLAY_W - 48, 2}, MC_GRAY_DARK);
        mc_display_fill_rect((mc_rect_t){32, y + (ROW_H - BOX) / 2, BOX, BOX}, MC_GRAY_BLACK);
        mc_display_fill_rect((mc_rect_t){36, y + (ROW_H - BOX) / 2 + 4, BOX - 8, BOX - 8}, MC_GRAY_WHITE);
        mc_display_fill_rect((mc_rect_t){96, y + 30, 200 + 20 * r, 20}, MC_GRAY_BLACK);
    }
}

static void toggle(int r)
{
    s_checked[r] = !s_checked[r];
    int y = BAR_H + r * ROW_H + (ROW_H - BOX) / 2;
    mc_display_fill_rect((mc_rect_t){42, y + 10, BOX - 20, BOX - 20}, s_checked[r] ? MC_GRAY_BLACK : MC_GRAY_WHITE);
}

static void picture(void)
{
    /* gradient with all four levels below the list */
    int y0 = BAR_H + ROWS * ROW_H + 16;
    int shift = s_picture++ % 4;
    for (int i = 0; i < 4; i++) {
        mc_display_fill_rect((mc_rect_t){24 + i * 108, y0, 108, 60}, (mc_gray_t)((i + shift) % 4));
    }
}

static void update_title(void)
{
    mc_display_stats_t st;
    mc_display_get_stats(&st);
    char title[128];
    snprintf(title, sizeof(title), "Mosscode Sim | fast %u | gray %u | full %u | partial %u/%d", st.fast, st.gray,
             st.full, st.partial_since_full, MC_DISPLAY_PARTIAL_LIMIT);
    sim_panel_set_title(&s_panel, title);
}

static void flush(bool force)
{
    mc_refresh_t done;
    if (mc_display_flush(force, &done) == MC_OK && done != MC_REFRESH_NONE) {
        printf("refresh: %s\n", mc_refresh_name(done));
    }
    update_title();
}

static void run_demo(bool headless)
{
    draw_list();
    flush(false);
    for (int step = 0; step < 14; step++) {
        if (!headless) {
            SDL_Delay(500);
            SDL_PumpEvents();
        }
        if (step == 4 || step == 9) {
            picture();
        } else {
            toggle(step % ROWS);
        }
        flush(false);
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
    update_title();

    if (demo) {
        run_demo(headless);
    } else {
        draw_list();
        flush(false);
        bool quit = false;
        while (!quit) {
            SDL_Event ev;
            if (!SDL_WaitEvent(&ev)) {
                break;
            }
            if (ev.type == SDL_QUIT) {
                quit = true;
            } else if (ev.type == SDL_WINDOWEVENT) {
                sim_panel_present(&s_panel);
            } else if (ev.type == SDL_KEYDOWN) {
                switch (ev.key.keysym.sym) {
                case SDLK_1: toggle(rand() % ROWS); flush(false); break;
                case SDLK_2: picture(); flush(false); break;
                case SDLK_f: flush(true); break;
                case SDLK_c:
                    mc_display_fill_rect((mc_rect_t){0, BAR_H, MC_DISPLAY_W, MC_DISPLAY_H - BAR_H}, MC_GRAY_WHITE);
                    memset(s_checked, 0, sizeof(s_checked));
                    flush(false);
                    break;
                case SDLK_q:
                case SDLK_ESCAPE: quit = true; break;
                default: break;
                }
            }
        }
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
