#include "mc_base.h"

#ifdef ESP_PLATFORM
#include "esp_random.h"
#else
#include <stdlib.h>
#include <sys/random.h>
#endif

const char *mc_err_name(mc_err_t err)
{
    switch (err) {
    case MC_OK: return "MC_OK";
    case MC_ERR_INVALID_ARG: return "MC_ERR_INVALID_ARG";
    case MC_ERR_INVALID_STATE: return "MC_ERR_INVALID_STATE";
    case MC_ERR_NO_MEM: return "MC_ERR_NO_MEM";
    case MC_ERR_DENIED: return "MC_ERR_DENIED";
    case MC_ERR_QUOTA: return "MC_ERR_QUOTA";
    case MC_ERR_NOT_FOUND: return "MC_ERR_NOT_FOUND";
    case MC_ERR_NOT_SUPPORTED: return "MC_ERR_NOT_SUPPORTED";
    case MC_ERR_BUF_TOO_SMALL: return "MC_ERR_BUF_TOO_SMALL";
    case MC_ERR_FULL: return "MC_ERR_FULL";
    case MC_ERR_IO: return "MC_ERR_IO";
    case MC_ERR_TIMEOUT: return "MC_ERR_TIMEOUT";
    case MC_ERR_CRASHED: return "MC_ERR_CRASHED";
    }
    return "MC_ERR_UNKNOWN";
}

uint32_t mc_hash_fnv1a(const char *s)
{
    uint32_t h = 2166136261u;
    while (s && *s) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

bool mc_app_id_valid(const char *id)
{
    if (!id || !(id[0] >= 'a' && id[0] <= 'z')) {
        return false;
    }
    size_t n = 0;
    char prev = 0;
    for (const char *p = id; *p; p++, n++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok || (c == '.' && prev == '.') || n >= MC_APP_ID_MAX - 1) {
            return false;
        }
        prev = c;
    }
    return prev != '.';
}

void mc_random(void *buf, size_t len)
{
#ifdef ESP_PLATFORM
    esp_fill_random(buf, len); /* true random while the radio (or bootloader RNG) runs */
#else
    uint8_t *p = buf;
    while (len) {
        ssize_t n = getrandom(p, len, 0);
        if (n <= 0) {
            abort(); /* no randomness: never continue with predictable keys */
        }
        p += n;
        len -= (size_t)n;
    }
#endif
}
