/*
 * Shell (L5): list of built-in apps, launcher, status bar, home screen and
 * the app pages. Every launched app gets a gate context, its own booked task
 * and an event queue; when its main function returns, the shell closes the
 * context. The shell also implements the gate's UI operations.
 */
#pragma once

#include "mc_gate_os.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_SHELL_MAX_APPS 32

typedef mc_err_t (*mc_app_main_t)(mc_app_t *app);

typedef struct {
    const mc_app_manifest_t *manifest; /* must stay valid */
    mc_app_main_t main;
    /* Optional: stops the app by force when it ignores MC_UI_EV_QUIT (WASM
     * apps: mc_wasm_terminate). C apps cannot be stopped safely. */
    mc_err_t (*kill)(const char *app_id);
} mc_shell_app_t;

#define MC_SHELL_QUIT_TIMEOUT_MS 3000

/** Adds a built-in app. MC_ERR_INVALID_STATE if the id is already registered. */
mc_err_t mc_shell_register(const mc_shell_app_t *app);

/**
 * Removes an app that does not run (e.g. uninstalled). MC_ERR_INVALID_STATE
 * while it runs. Not from the UI thread (takes the UI lock).
 */
mc_err_t mc_shell_unregister(const char *app_id);

size_t mc_shell_app_count(void);

/** Starts an app in its own task, in the background. MC_ERR_INVALID_STATE if it already runs. */
mc_err_t mc_shell_launch(const char *app_id);

/**
 * Like a tap in the launcher: starts the app if needed and brings it to the
 * front. Not from the UI thread (takes the UI lock).
 */
mc_err_t mc_shell_open(const char *app_id);

/**
 * Asks a running app to end (MC_UI_EV_QUIT). If it still runs after the quit
 * timeout, the shell stops it by force (kill) or, if that is not possible,
 * tells the user. An app that ends with MC_ERR_CRASHED counts as crashed.
 */
mc_err_t mc_shell_stop(const char *app_id);

/** Quit timeout in milliseconds (tests use a short one). */
void mc_shell_set_quit_timeout(uint32_t ms);

/** Apps without BACKGROUND are paused when left (they get MC_UI_EV_BACKGROUND,
 *  then their next wait lasts until they are opened again, with
 *  MC_UI_EV_FOREGROUND). At most this many stay paused; the oldest then ends
 *  with MC_UI_EV_QUIT. 0 ends them at once as before. */
#define MC_SHELL_PAUSED_MAX 3
void mc_shell_set_paused_max(uint32_t n);
size_t mc_shell_paused_count(void);
/** Ends @p app_id if it is paused and waits for it (store: update, remove). */
mc_err_t mc_shell_end_paused(const char *app_id, uint32_t timeout_ms);

/**
 * Books a crash for the app that ran in the task @p task_name (from the core
 * dump after a reboot). MC_ERR_NOT_FOUND if no app ran under that name.
 */
mc_err_t mc_shell_record_crash_by_task(const char *task_name);

/** True if the app may run in the background (capability and no safe mode). */
bool mc_shell_may_background(const char *app_id);

bool mc_shell_running(const char *app_id);
size_t mc_shell_running_count(void);

/** True if every running app waits for its next event and none is queued
 *  (apps that poll with a timeout count as idle between two polls), and the
 *  shell has shown every change of notifications, apps and alarms. For the
 *  simulator demo and tests: they wait for this instead of a fixed time. */
bool mc_shell_apps_idle(void);

/** Name of an app in the active language (texts of a built-in app, else its name, else the id). */
const char *mc_shell_display_name(const mc_app_manifest_t *m);

/** Id of the foreground app, or NULL when the home screen is shown. */
const char *mc_shell_foreground(void);

/** Fills the UI entries and app_closed of the gate ops table. Call before mc_gate_init(). */
void mc_shell_fill_gate_ops(mc_gate_ops_t *ops);

/**
 * Builds the status bar and home screen (needs the display service).
 * Call without holding the UI lock, after registering the apps.
 */
mc_err_t mc_shell_ui_start(void);

#ifdef __cplusplus
}
#endif
