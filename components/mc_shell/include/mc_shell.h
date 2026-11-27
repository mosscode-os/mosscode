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

#define MC_SHELL_MAX_APPS 16

typedef mc_err_t (*mc_app_main_t)(mc_app_t *app);

typedef struct {
    const mc_app_manifest_t *manifest; /* must stay valid */
    mc_app_main_t main;
} mc_shell_app_t;

/** Adds a built-in app. MC_ERR_INVALID_STATE if the id is already registered. */
mc_err_t mc_shell_register(const mc_shell_app_t *app);

size_t mc_shell_app_count(void);

/** Starts an app in its own task, in the background. MC_ERR_INVALID_STATE if it already runs. */
mc_err_t mc_shell_launch(const char *app_id);

/**
 * Like a tap in the launcher: starts the app if needed and brings it to the
 * front. Not from the UI thread (takes the UI lock).
 */
mc_err_t mc_shell_open(const char *app_id);

/** Asks a running app to end (MC_UI_EV_QUIT). */
mc_err_t mc_shell_stop(const char *app_id);

bool mc_shell_running(const char *app_id);
size_t mc_shell_running_count(void);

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
