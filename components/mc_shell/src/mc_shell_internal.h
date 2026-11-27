#pragma once

#include "mc_shell.h"

typedef struct {
    bool used;
    mc_shell_app_t app;
    bool running;
    mc_app_t *ctx;
} mc_shell_entry_t;

/* Registered app number i (0-based) or NULL; entries never move. */
const mc_shell_entry_t *mc_shell_entry(size_t i);

/* Display name for an app id (manifest name, else the id). */
const char *mc_shell_app_name(const char *app_id);
