/* Returns 0 if the host behaves, else the number of the failed check. */
#include "imports.h"

APP_MAIN
{
    /* pointers outside the 64 KiB linear memory are refused, not followed */
    if (mc_ui_next_event((void *)0x20000, 0) != -1) return 1;
    if (mc_ui_get_value(1, (int32_t *)0xFFFFFFFC) != -1) return 2;
    /* the app's own store works through the sandbox */
    int32_t v = 1234, r = 0;
    if (mc_kv_set("v", &v, sizeof(v)) != 0) return 3;
    if (mc_kv_get("v", &r, sizeof(r)) != (int32_t)sizeof(r) || r != 1234) return 4;
    /* no NOTIFY in the manifest: denied */
    if (mc_notify("hallo") != -4) return 5;
    if (mc_time_now_ms() < 0) return 6;
    return 0;
}
