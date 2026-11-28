#include <stdlib.h>
#include <string.h>

#include "sdl_panel.h"

/* Paper-like colors for the 4 gray levels. */
static const uint32_t GRAY_ARGB[4] = {0xFF202020u, 0xFF6B6B6Bu, 0xFFB5B5B5u, 0xFFF2F0E8u};

/* Frame colors per refresh kind: fast green, gray blue, full red. */
static uint32_t mode_color(mc_refresh_t mode)
{
    switch (mode) {
    case MC_REFRESH_FAST: return 0xFF2EA043u;
    case MC_REFRESH_GRAY: return 0xFF2F81F7u;
    case MC_REFRESH_FULL: return 0xFFD1242Fu;
    default: return 0;
    }
}

mc_err_t sim_panel_open(sim_panel_t *p, int win_w, bool headless)
{
    memset(p, 0, sizeof(*p));
    p->win_w = win_w < 120 ? 120 : win_w;
    p->headless = headless;
    p->frames = true;
    p->lock = SDL_CreateMutex();
    p->pixels = malloc(sizeof(uint32_t) * MC_DISPLAY_W * MC_DISPLAY_H);
    if (!p->pixels) {
        return MC_ERR_NO_MEM;
    }
    for (size_t i = 0; i < (size_t)MC_DISPLAY_W * MC_DISPLAY_H; i++) {
        p->pixels[i] = GRAY_ARGB[MC_GRAY_WHITE];
    }
    if (headless) {
        return MC_OK;
    }
    /* Smooth scaling (no blocky pixels when the window is not 1:1) and full
     * resolution on HiDPI screens. */
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    p->win = SDL_CreateWindow("Mosscode Sim", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, p->win_w,
                              p->win_w * MC_DISPLAY_H / MC_DISPLAY_W, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!p->win) {
        return MC_ERR_IO;
    }
    p->ren = SDL_CreateRenderer(p->win, -1, 0);
    if (!p->ren) {
        return MC_ERR_IO;
    }
    SDL_RenderSetLogicalSize(p->ren, MC_DISPLAY_W, MC_DISPLAY_H);
    p->tex = SDL_CreateTexture(p->ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, MC_DISPLAY_W,
                               MC_DISPLAY_H);
    return p->tex ? MC_OK : MC_ERR_IO;
}

void sim_panel_close(sim_panel_t *p)
{
    if (p->tex) SDL_DestroyTexture(p->tex);
    if (p->ren) SDL_DestroyRenderer(p->ren);
    if (p->win) SDL_DestroyWindow(p->win);
    if (p->lock) SDL_DestroyMutex(p->lock);
    free(p->pixels);
    memset(p, 0, sizeof(*p));
}

static void draw_frame(uint32_t *px, mc_rect_t a, uint32_t color)
{
    const int t = 3;
    for (int y = a.y - t; y < a.y + a.h + t; y++) {
        for (int x = a.x - t; x < a.x + a.w + t; x++) {
            bool inside = x >= a.x && x < a.x + a.w && y >= a.y && y < a.y + a.h;
            if (!inside && x >= 0 && y >= 0 && x < MC_DISPLAY_W && y < MC_DISPLAY_H) {
                px[(size_t)y * MC_DISPLAY_W + x] = color;
            }
        }
    }
}

static void show(sim_panel_t *p, const uint32_t *px)
{
    SDL_UpdateTexture(p->tex, NULL, px, MC_DISPLAY_W * (int)sizeof(uint32_t));
    SDL_RenderClear(p->ren);
    SDL_RenderCopy(p->ren, p->tex, NULL, NULL);
    SDL_RenderPresent(p->ren);
}

/* Frontlight: lights up the paper in a warm tone; dark ink stays dark. */
static uint32_t lit(uint32_t argb, int level)
{
    if (level <= 0) {
        return argb;
    }
    static const int warm[3] = {255, 226, 170};
    int ch[3] = {(int)(argb >> 16) & 255, (int)(argb >> 8) & 255, (int)argb & 255};
    int strength = 20 + level * 60 / 100; /* percent of the way to the warm tone */
    for (int i = 0; i < 3; i++) {
        int k = strength * ch[i] / 255;  /* bright pixels take more light */
        ch[i] += (warm[i] - ch[i]) * k / 100;
    }
    return 0xFF000000u | (uint32_t)ch[0] << 16 | (uint32_t)ch[1] << 8 | (uint32_t)ch[2];
}

/* Copy of the panel as seen: frontlight, optionally the refresh frame. */
static uint32_t *compose(sim_panel_t *p, bool overlay)
{
    size_t n = (size_t)MC_DISPLAY_W * MC_DISPLAY_H;
    uint32_t *copy = malloc(n * sizeof(uint32_t));
    if (!copy) {
        return NULL;
    }
    int level = atomic_load(&p->light);
    bool inverted = atomic_load(&p->flashing);
    SDL_LockMutex(p->lock);
    for (size_t i = 0; i < n; i++) {
        uint32_t px = inverted ? (0xFF000000u | (~p->pixels[i] & 0x00FFFFFFu)) : p->pixels[i];
        copy[i] = lit(px, level);
    }
    mc_refresh_t mode = p->last_mode;
    mc_rect_t a = p->last_area;
    SDL_UnlockMutex(p->lock);
    if (overlay && mode != MC_REFRESH_NONE) {
        if (mode == MC_REFRESH_FULL) {
            a = (mc_rect_t){3, 3, MC_DISPLAY_W - 6, MC_DISPLAY_H - 6};
        }
        draw_frame(copy, a, mode_color(mode));
    }
    return copy;
}

void sim_panel_frontlight(void *ctx, int level)
{
    sim_panel_t *p = ctx;
    atomic_store(&p->light, level);
    atomic_store(&p->light_dirty, true);
}

void sim_panel_poll(sim_panel_t *p)
{
    bool light = atomic_exchange(&p->light_dirty, false);
    if (atomic_exchange(&p->dirty, false) || light) {
        sim_panel_present(p);
    }
}

mc_err_t sim_panel_refresh(void *ctx, mc_refresh_t mode, mc_rect_t a, const uint8_t *fb)
{
    sim_panel_t *p = ctx;

    /* Like the panel: the new picture appears when the refresh is done. A
     * full refresh flashes (inverted picture) during its first half. */
    if (mode == MC_REFRESH_FULL) {
        atomic_store(&p->flashing, true);
        atomic_store(&p->dirty, true);
        SDL_Delay((Uint32)(p->full_ms / 2));
    } else {
        SDL_Delay((Uint32)p->partial_ms);
    }
    SDL_LockMutex(p->lock);

    /* A fast refresh drives pixels only to black or white; gray shows as a
     * 2x2 dot pattern (light = 1 of 4 dots black, dark = 3 of 4), like the
     * PaperMono driver does for its black-and-white partial refresh. */
    for (int y = a.y; y < a.y + a.h; y++) {
        for (int x = a.x; x < a.x + a.w; x++) {
            size_t i = (size_t)y * MC_DISPLAY_W + x;
            unsigned g = (fb[i >> 2] >> ((3u - (i & 3u)) * 2u)) & 3u;
            if (mode == MC_REFRESH_FAST) {
                bool corner = (x & 1) == 0 && (y & 1) == 0;
                bool white = g == MC_GRAY_WHITE || (g == MC_GRAY_LIGHT && !corner) || (g == MC_GRAY_DARK && corner);
                g = white ? MC_GRAY_WHITE : MC_GRAY_BLACK;
            }
            p->pixels[i] = GRAY_ARGB[g];
        }
    }
    p->last_mode = mode;
    p->last_area = a;
    SDL_UnlockMutex(p->lock);
    atomic_store(&p->flashing, false);
    atomic_store(&p->dirty, true);
    if (mode == MC_REFRESH_FULL) {
        SDL_Delay((Uint32)(p->full_ms - p->full_ms / 2));
    }
    return MC_OK;
}

void sim_panel_present(sim_panel_t *p)
{
    if (p->headless) {
        return;
    }
    uint32_t *px = compose(p, p->frames);
    show(p, px ? px : p->pixels);
    free(px);
}

void sim_panel_set_title(sim_panel_t *p, const char *title)
{
    if (p->win) {
        SDL_SetWindowTitle(p->win, title);
    }
}

mc_err_t sim_panel_save_bmp(sim_panel_t *p, const char *path, bool overlay)
{
    uint32_t *px = compose(p, overlay);
    if (!px) {
        return MC_ERR_NO_MEM;
    }
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(px, MC_DISPLAY_W, MC_DISPLAY_H, 32,
                                                        MC_DISPLAY_W * (int)sizeof(uint32_t),
                                                        SDL_PIXELFORMAT_ARGB8888);
    int rc = s ? SDL_SaveBMP(s, path) : -1;
    if (s) SDL_FreeSurface(s);
    free(px);
    return rc == 0 ? MC_OK : MC_ERR_IO;
}
