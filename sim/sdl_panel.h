/* E-paper panel in an SDL window (or headless) for the PC simulator. */
#pragma once

#include <SDL.h>
#include <stdatomic.h>

#include "mc_display.h"

typedef struct {
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    SDL_mutex *lock;    /* pixels, last_mode, last_area: written by the refresh task */
    uint32_t *pixels;   /* MC_DISPLAY_W x MC_DISPLAY_H, ARGB8888, what the panel shows */
    int win_w;          /* window width in screen points; the height follows */
    bool headless;
    int partial_ms;     /* simulated duration of a partial refresh */
    int full_ms;        /* ... and of a full refresh (the first half flashes) */
    mc_refresh_t last_mode;
    mc_rect_t last_area;
    atomic_bool flashing;   /* a full refresh shows the inverted picture */
    atomic_bool dirty;      /* the main loop should show the panel again */
    bool frames;            /* show the colored refresh frames (simulator only) */
    atomic_int light;       /* frontlight 0..100, set from any thread */
    atomic_bool light_dirty;
} sim_panel_t;

/* Opens the panel; @p win_w = window width in screen points (480 = 1:1). */
mc_err_t sim_panel_open(sim_panel_t *p, int win_w, bool headless);
void sim_panel_close(sim_panel_t *p);

/* mc_display_panel_t callback; ctx is the sim_panel_t. Runs in the refresh
 * task and takes as long as the real panel would (partial_ms, full_ms). */
mc_err_t sim_panel_refresh(void *ctx, mc_refresh_t mode, mc_rect_t area, const uint8_t *fb);

/* mc_frontlight_backend_t callback; only stores the level (any thread). */
void sim_panel_frontlight(void *ctx, int level);

/* Shows the panel again if it or the frontlight changed. Call from the main thread. */
void sim_panel_poll(sim_panel_t *p);

/* Shows the panel with a colored frame around the last refreshed area. */
void sim_panel_present(sim_panel_t *p);
void sim_panel_set_title(sim_panel_t *p, const char *title);

/* Saves the panel as BMP (with frontlight), with the refresh frame if @p overlay is set. */
mc_err_t sim_panel_save_bmp(sim_panel_t *p, const char *path, bool overlay);
