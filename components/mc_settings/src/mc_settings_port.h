#pragma once

#include "mc_settings.h"

mc_err_t mc_settings_port_init(void);
mc_err_t mc_settings_port_get(const char *ns, const char *key, void *buf, size_t *len);
mc_err_t mc_settings_port_set(const char *ns, const char *key, const void *buf, size_t len);
mc_err_t mc_settings_port_erase(const char *ns, const char *key);
mc_err_t mc_settings_port_erase_all(const char *ns);
