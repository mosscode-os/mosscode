#include "app_counter.h"

const mc_app_manifest_t app_counter_manifest = {
    .id = "os.mosscode.counter",
    .name = "Zähler",
    .version = "0.1.0",
    .caps = MC_CAP_NOTIFY,
    .psram_kib = 80, /* 64 KiB linear memory + module copy */
    .stack_kib = 16, /* the interpreter runs on the app task's stack */
    .icon = MC_ICON_LIST,
};
