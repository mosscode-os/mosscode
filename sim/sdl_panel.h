/* E-paper panel in an SDL window (or headless) for the PC simulator. */
#pragma once

#include <SDL.h>

#include "mc_display.h"

typedef struct {
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    uint32_t *pixels;   /* MC_DISPLAY_W x MC_DISPLAY_H, ARGB8888, what the panel shows */
    int scale;
    bool headless;
    int flash_ms;       /* duration of the flash of a full refresh */
    mc_refresh_t last_mode;
    mc_rect_t last_area;
} sim_panel_t;

mc_err_t sim_panel_open(sim_panel_t *p, int scale, bool headless);
void sim_panel_close(sim_panel_t *p);

/* mc_display_panel_t callback; ctx is the sim_panel_t. */
mc_err_t sim_panel_refresh(void *ctx, mc_refresh_t mode, mc_rect_t area, const uint8_t *fb);

/* Shows the panel with a colored frame around the last refreshed area. */
void sim_panel_present(sim_panel_t *p);
void sim_panel_set_title(sim_panel_t *p, const char *title);

/* Saves the panel as BMP, with the refresh frame if @p overlay is set. */
mc_err_t sim_panel_save_bmp(sim_panel_t *p, const char *path, bool overlay);
