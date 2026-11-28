#pragma once

#include "mc_sem.h"
#include "mc_shell.h"

#define MC_SHELL_EVENTS 16

typedef struct mc_shell_appui mc_shell_appui_t;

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
    /* Page and widgets; created on the first UI call, only under the UI lock. */
    mc_shell_appui_t *ui;
    /* Event queue, under the shell lock. */
    mc_sem_t ev_sem;
    mc_ui_event_t ev[MC_SHELL_EVENTS];
    size_t ev_head;
    size_t ev_count;
} mc_shell_entry_t;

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

/* Foreground handling, caller holds the UI lock. NULL shows the home screen. */
void mc_shell_show_locked(mc_shell_entry_t *e);
mc_shell_entry_t *mc_shell_foreground_locked(void);
/* Launcher action (tap on an app), caller holds the UI lock. */
mc_err_t mc_shell_open_locked(mc_shell_entry_t *e);

/* OS keyboard for a text area (an lv_obj_t *); caller holds the UI lock. */
void mc_shell_keyboard_show_locked(void *textarea);
void mc_shell_keyboard_hide_locked(void);

/* Container for app pages; NULL until the shell UI runs. Under the UI lock. */
void *mc_shell_app_area(void);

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
