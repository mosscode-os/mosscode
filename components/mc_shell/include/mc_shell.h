/*
 * Shell (L5): list of built-in apps, launcher, status bar and home screen.
 * Every launched app gets a gate context and its own booked task; when its
 * main function returns, the shell closes the context.
 */
#pragma once

#include "mc_gate.h"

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

/** Starts an app in its own task. MC_ERR_INVALID_STATE if it is already running. */
mc_err_t mc_shell_launch(const char *app_id);

bool mc_shell_running(const char *app_id);

/**
 * Builds the status bar and home screen (needs the display service).
 * Call without holding the UI lock, after registering the apps.
 */
mc_err_t mc_shell_ui_start(void);

#ifdef __cplusplus
}
#endif
