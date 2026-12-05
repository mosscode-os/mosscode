#pragma once

#include "mc_sem.h"
#include "mc_shell.h"

#define MC_SHELL_EVENTS 16

typedef struct mc_shell_appui mc_shell_appui_t;
typedef struct mc_shell_canvas mc_shell_canvas_t;

typedef struct {
    bool used;
    bool reserved;  /* being registered */
    bool sem_ready; /* ev_sem initialised; survives unregistering */
    mc_shell_app_t app;
    bool running;
    mc_app_t *ctx;
    uint32_t run;      /* counts the starts, so a late stop does not hit a new run */
    uint32_t stop_run; /* run that was asked to stop */
    bool killed;       /* stopped by force in this run */
    bool relaunch;     /* start again once it ended (new language) */
    bool relaunch_front; /* ... in the foreground */
    /* Page and widgets; created on the first UI call, only under the UI lock. */
    mc_shell_appui_t *ui;
    /* Full-screen picture (CANVAS); created by the first canvas call, same rules as ui. */
    mc_shell_canvas_t *canvas;
    /* Event queue, under the shell lock. */
    mc_sem_t ev_sem;
    mc_ui_event_t ev[MC_SHELL_EVENTS];
    size_t ev_head;
    size_t ev_count;
    bool waiting;      /* the app waits in mc_shell_pop_event() */
    /* Paused (left without BACKGROUND): its next wait lasts until it comes back
     * to the front or is asked to quit. Under the shell lock. */
    bool paused;
    uint32_t paused_seq; /* order of pausing: the oldest goes first */
} mc_shell_entry_t;

/* Pauses @p e (it gets MC_UI_EV_BACKGROUND first); ends the oldest paused app
 * if more than the limit are paused. */
void mc_shell_pause(mc_shell_entry_t *e);
/* Wakes a paused app (it gets MC_UI_EV_FOREGROUND). */
void mc_shell_resume(mc_shell_entry_t *e);

/* Registered app number i (0-based) or NULL. Entries never move; an entry is
 * only reused after mc_shell_unregister(), which holds the UI lock. */
mc_shell_entry_t *mc_shell_entry(size_t i);
mc_shell_entry_t *mc_shell_find(const char *app_id);

/* Display name for an app id (manifest name, else the id). */
const char *mc_shell_app_name(const char *app_id);

/* Event queue of an app. Push is safe from any thread, also the UI thread. */
void mc_shell_push_event(mc_shell_entry_t *e, mc_ui_event_kind_t kind, mc_ui_id_t id, int32_t value);
mc_err_t mc_shell_pop_event(mc_shell_entry_t *e, mc_ui_event_t *ev, uint32_t timeout_ms);

/* Sends QUIT and starts the timeout; safe from the UI thread. */
void mc_shell_request_stop(mc_shell_entry_t *e);

/* New language: every running app is asked to quit and starts again once it
 * ended (the foreground one in the foreground). UI lock held. */
void mc_shell_restart_apps_locked(void);
/* Starts the apps of mc_shell_restart_apps_locked() that have ended. UI lock held. */
void mc_shell_relaunch_locked(void);

/* Task name of an app: the last part of its id, so it does not change with
 * the language (crashes are matched by it after a reboot). */
const char *mc_shell_task_name(const mc_app_manifest_t *m);

/* Foreground handling, caller holds the UI lock. NULL shows the home screen. */
void mc_shell_show_locked(mc_shell_entry_t *e);
mc_shell_entry_t *mc_shell_foreground_locked(void);
/* Leaves the foreground app for the home screen (like the pill in the status
 * bar): it gets BACKGROUND, or QUIT without that capability. UI lock held. */
void mc_shell_leave_locked(void);
/* Launcher action (tap on an app), caller holds the UI lock. */
mc_err_t mc_shell_open_locked(mc_shell_entry_t *e);

/* The OS keyboard object (an lv_keyboard) or NULL; for tests. UI lock held. */
void *mc_shell_keyboard_obj_locked(void);

/* OS keyboard for a text area (an lv_obj_t *); caller holds the UI lock. */
void mc_shell_keyboard_show_locked(void *textarea);
void mc_shell_keyboard_hide_locked(void);

/* Container for app pages; NULL until the shell UI runs. Under the UI lock. */
void *mc_shell_app_area(void);

/* True while the UI timer still has to show a change (notifications, the
 * list of apps, an alarm notice). */
bool mc_shell_ui_pending(void);

/* The list of apps changed: rebuilds the launcher. Caller holds the UI lock. */
void mc_shell_ui_apps_changed_locked(void);
/* Same from any thread without the UI lock: the UI timer rebuilds it. */
void mc_shell_ui_apps_changed(void);

/* Gate UI ops (mc_shell_appui.c). */
void mc_shell_appui_fill_ops(mc_gate_ops_t *ops);
/* LVGL page of an app or NULL; caller holds the UI lock. */
void *mc_shell_appui_page(mc_shell_entry_t *e);
/* Deletes the page of an app; caller holds the UI lock. */
void mc_shell_appui_destroy_locked(mc_shell_entry_t *e);

/* Gate canvas ops (mc_shell_canvas.c). */
void mc_shell_canvas_fill_ops(mc_gate_ops_t *ops);
/* Shows the canvas of @p fg if it is switched on and hides all others; caller holds the UI lock. */
void mc_shell_canvas_show_locked(mc_shell_entry_t *fg);
/* True if @p e shows its canvas instead of its page. */
bool mc_shell_canvas_on_locked(const mc_shell_entry_t *e);
/* Deletes the canvas of an app; caller holds the UI lock. */
void mc_shell_canvas_destroy_locked(mc_shell_entry_t *e);
