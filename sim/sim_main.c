/*
 * Mosscode simulator: runs the OS boot on the PC with an SDL window as the
 * E-paper panel and the mouse as touch. Colored frames show which refresh
 * the planner chose: green = fast partial, blue = gray partial, red = full.
 *
 * Mouse: tap checkboxes and the button. Keys: 1 = toggle a random checkbox,
 * f = full refresh, q/Esc = quit.
 *
 * Options: --scale N (window size in half steps, default 2 = 480x800)
 *          --demo     run a scripted sequence
 *          --headless no window (with --demo)
 *          --screenshot FILE.bmp  save the panel at the end
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "mc_boot.h"
#include "mc_display.h"
#include "mc_tasks.h"
#include "sdl_panel.h"

enum { BAR_H = 48, ITEMS = 8 };

static sim_panel_t s_panel;
static lv_obj_t *s_boxes[ITEMS];
static lv_obj_t *s_status;
static int s_counter;

static void update_title(void)
{
    mc_display_stats_t st;
    mc_display_get_stats(&st);
    char title[128];
    snprintf(title, sizeof(title), "Mosscode Sim | fast %u | gray %u | full %u | partial %u/%d", st.fast, st.gray,
             st.full, st.partial_since_full, MC_DISPLAY_PARTIAL_LIMIT);
    sim_panel_set_title(&s_panel, title);
}

static void count_clicked(lv_event_t *e)
{
    (void)e;
    lv_label_set_text_fmt(s_status, "Tipp Nr. %d", ++s_counter);
}

/* Demo page below the boot status bar: a list of checkboxes and a button.
 * Caller holds the UI lock. */
static void build_page(void)
{
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    lv_obj_set_size(page, MC_DISPLAY_W, MC_DISPLAY_H - BAR_H);
    lv_obj_set_pos(page, 0, BAR_H);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(page, 18, 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_radius(page, 0, 0);

    for (int i = 0; i < ITEMS; i++) {
        s_boxes[i] = lv_checkbox_create(page);
        char text[32];
        snprintf(text, sizeof(text), "Eintrag %d", i + 1);
        lv_checkbox_set_text(s_boxes[i], text);
    }

    lv_obj_t *btn = lv_button_create(page);
    lv_obj_add_event_cb(btn, count_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, "Tippen");

    s_status = lv_label_create(page);
    lv_label_set_text(s_status, "Noch nicht getippt");
}

static void toggle(int i)
{
    mc_display_ui_lock();
    if (lv_obj_has_state(s_boxes[i], LV_STATE_CHECKED)) {
        lv_obj_remove_state(s_boxes[i], LV_STATE_CHECKED);
    } else {
        lv_obj_add_state(s_boxes[i], LV_STATE_CHECKED);
    }
    mc_display_ui_unlock();
}

static void render(void)
{
    mc_display_stats_t before, after;
    mc_display_get_stats(&before);
    mc_display_ui_render_now();
    mc_display_get_stats(&after);
    if (after.full != before.full) printf("refresh: full\n");
    if (after.gray != before.gray) printf("refresh: gray\n");
    if (after.fast != before.fast) printf("refresh: fast\n");
    update_title();
}

static void run_demo(bool headless)
{
    render();
    for (int step = 0; step < 13; step++) {
        if (!headless) {
            SDL_Delay(500);
            SDL_PumpEvents();
        }
        if (step == 5) {
            mc_display_ui_lock();
            count_clicked(NULL);
            mc_display_ui_unlock();
        } else {
            toggle(step % ITEMS);
        }
        render();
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
                    toggle(rand() % ITEMS);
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

    mc_display_ui_lock();
    build_page();
    mc_display_ui_unlock();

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
