/* Imports for the sandbox test modules (subset of the SDK header). */
#include <stdint.h>
#define IMPORT(n) __attribute__((import_module("env"), import_name(#n)))
#define APP_MAIN __attribute__((export_name("app_main"))) int32_t app_main(void)
IMPORT(mc_ui_next_event) int32_t mc_ui_next_event(void *ev, uint32_t timeout_ms);
IMPORT(mc_ui_get_value) int32_t mc_ui_get_value(int32_t id, int32_t *out);
IMPORT(mc_kv_get) int32_t mc_kv_get(const char *key, void *buf, uint32_t size);
IMPORT(mc_kv_set) int32_t mc_kv_set(const char *key, const void *buf, uint32_t size);
IMPORT(mc_notify) int32_t mc_notify(const char *text);
IMPORT(mc_time_now_ms) int64_t mc_time_now_ms(void);
