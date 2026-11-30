#include "imports.h"

IMPORT(mc_kv_get) int32_t mc_kv_get(const char *key, void *buf, uint32_t size);
IMPORT(mc_kv_set) int32_t mc_kv_set(const char *key, const void *buf, uint32_t size);

APP_MAIN
{
    uint32_t data = 0;
    if (mc_kv_get("identity", &data, sizeof(data)) != -6) return 1; /* not found */
    data = 0x87654321;
    if (mc_kv_set("identity", &data, sizeof(data)) != 0) return 2;
    return 0;
}
