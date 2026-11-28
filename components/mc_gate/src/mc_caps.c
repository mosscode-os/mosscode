#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_caps.h"

static const char *const s_names[MC_CAP_COUNT] = {
    "LORA_TX", "LORA_RX", "NFC",     "NET",        "BT",          "SD",     "SECRETS", "NOTIFY",
    "BACKGROUND", "SENSORS", "AUDIO", "FRONTLIGHT", "EPD_REFRESH", "CANVAS", "SYSTEM", "INSTALL",
};

const char *mc_cap_name(mc_caps_t cap)
{
    for (unsigned i = 0; i < MC_CAP_COUNT; i++) {
        if (cap == (1u << i)) {
            return s_names[i];
        }
    }
    return NULL;
}

mc_err_t mc_cap_from_name(const char *name, mc_caps_t *out)
{
    if (!name || !out) {
        return MC_ERR_INVALID_ARG;
    }
    for (unsigned i = 0; i < MC_CAP_COUNT; i++) {
        if (strcmp(name, s_names[i]) == 0) {
            *out = 1u << i;
            return MC_OK;
        }
    }
    return MC_ERR_NOT_FOUND;
}

static mc_err_t parse_psram(const char *value, uint32_t *out)
{
    if (!*value) {
        return MC_ERR_INVALID_ARG;
    }
    char *end = NULL;
    unsigned long v = strtoul(value, &end, 10);
    if (*end != '\0' || v == 0 || v > 8192) { /* at most the 8 MiB PSRAM */
        return MC_ERR_INVALID_ARG;
    }
    *out = (uint32_t)v;
    return MC_OK;
}

mc_err_t mc_caps_parse(const char *const *names, size_t count, mc_caps_t *caps, uint32_t *psram_kib)
{
    if ((!names && count) || !caps) {
        return MC_ERR_INVALID_ARG;
    }
    mc_caps_t result = 0;
    for (size_t i = 0; i < count; i++) {
        const char *n = names[i];
        if (n && strncmp(n, "PSRAM=", 6) == 0) {
            if (!psram_kib) {
                return MC_ERR_INVALID_ARG;
            }
            mc_err_t err = parse_psram(n + 6, psram_kib);
            if (err != MC_OK) {
                return err;
            }
            continue;
        }
        mc_caps_t c;
        mc_err_t err = mc_cap_from_name(n, &c);
        if (err != MC_OK) {
            return err;
        }
        result |= c;
    }
    *caps = result;
    return MC_OK;
}

size_t mc_caps_format(mc_caps_t caps, char *buf, size_t len)
{
    if (!buf) {
        len = 0;
    }
    if (len) {
        buf[0] = '\0';
    }
    size_t need = 0;
    for (unsigned i = 0; i < MC_CAP_COUNT; i++) {
        if (!(caps & (1u << i))) {
            continue;
        }
        const char *sep = need ? "," : "";
        if (need < len) {
            snprintf(buf + need, len - need, "%s%s", sep, s_names[i]);
        }
        need += strlen(sep) + strlen(s_names[i]);
    }
    return need;
}
