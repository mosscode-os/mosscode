/*
 * Gate app API (L4). Apps include only this header (plus mc_caps.h and
 * mc_base.h). Every call names the calling app and is checked against its
 * capabilities; a missing capability returns MC_ERR_DENIED and logs a line.
 */
#pragma once

#include "mc_base.h"
#include "mc_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Gate ABI version. os_min in a manifest refers to it. */
#define MC_GATE_ABI_MAJOR 0
#define MC_GATE_ABI_MINOR 1

typedef struct {
    const char *id;       /**< reverse DNS, e.g. "de.example.weather" */
    const char *name;     /**< display name */
    const char *version;  /**< semver */
    mc_caps_t caps;
    uint32_t psram_kib;   /**< PSRAM quota */
    uint32_t internal_kib;/**< internal SRAM quota, keep small */
    uint32_t stack_kib;   /**< stack of the app task */
} mc_app_manifest_t;

/** Opaque app context, created by the OS when it starts the app. */
typedef struct mc_app mc_app_t;

typedef enum {
    MC_GATE_MEM_INTERNAL = 0,
    MC_GATE_MEM_PSRAM = 1,
} mc_gate_mem_t;

/* Own key/value store of the app (no capability needed). Keys: 1..15 chars. */
mc_err_t mc_gate_kv_get(mc_app_t *app, const char *key, void *buf, size_t *len);
mc_err_t mc_gate_kv_set(mc_app_t *app, const char *key, const void *buf, size_t len);

/* Milliseconds since boot. */
mc_err_t mc_gate_time_now_ms(mc_app_t *app, int64_t *out);

/* Notification in the status bar. Needs NOTIFY. */
mc_err_t mc_gate_notify_post(mc_app_t *app, const char *text);

/* Full E-paper refresh (with flashing) to clear ghosting. Needs EPD_REFRESH;
 * normal refreshes are chosen by the OS. */
mc_err_t mc_gate_display_full_refresh(mc_app_t *app);

/* ---- User interface ----------------------------------------------------
 * An app describes its page as a tree of widgets; the OS draws it and decides
 * how the E-paper refreshes. Only the foreground app is visible; changes of
 * background apps take effect when they come to the front. Widgets are
 * addressed by ids; MC_UI_ROOT is the page itself. Calls return
 * MC_ERR_NOT_SUPPORTED when there is no display or the app was not started
 * by the shell (apps must cope with that).
 */
typedef int32_t mc_ui_id_t;
#define MC_UI_ROOT 0
#define MC_UI_WAIT_FOREVER UINT32_MAX

typedef enum {
    MC_UI_TEXT = 1,   /* wrapped text */
    MC_UI_HEADING,    /* large text */
    MC_UI_BUTTON,     /* sends MC_UI_EV_CLICK */
    MC_UI_SWITCH,     /* text with on/off switch, value 0/1, sends MC_UI_EV_CHANGE */
    MC_UI_LIST,       /* container for MC_UI_LIST_ITEM */
    MC_UI_LIST_ITEM,  /* only inside a list, sends MC_UI_EV_CLICK */
    MC_UI_PROGRESS,   /* bar, value 0..100 */
} mc_ui_kind_t;

typedef enum {
    MC_UI_EV_CLICK = 1,   /* id = widget */
    MC_UI_EV_CHANGE,      /* id = widget, value = new value */
    MC_UI_EV_FOREGROUND,  /* the app is visible again */
    MC_UI_EV_BACKGROUND,  /* the user left the app; it may keep working (BACKGROUND) */
    MC_UI_EV_QUIT,        /* the app should end soon: return from its main function */
} mc_ui_event_kind_t;

typedef struct {
    mc_ui_event_kind_t kind;
    mc_ui_id_t id;
    int32_t value;
} mc_ui_event_t;

/* Adds a widget at the end of @p parent (MC_UI_ROOT or a list for list items). */
mc_err_t mc_gate_ui_add(mc_app_t *app, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text, mc_ui_id_t *out_id);
mc_err_t mc_gate_ui_set_text(mc_app_t *app, mc_ui_id_t id, const char *text);
/* Value of a switch (0/1) or progress bar (0..100). */
mc_err_t mc_gate_ui_set_value(mc_app_t *app, mc_ui_id_t id, int32_t value);
mc_err_t mc_gate_ui_get_value(mc_app_t *app, mc_ui_id_t id, int32_t *out);
/* Removes a widget and its children. */
mc_err_t mc_gate_ui_remove(mc_app_t *app, mc_ui_id_t id);
/* Waits for the next event. MC_ERR_TIMEOUT if none came in time. */
mc_err_t mc_gate_ui_next_event(mc_app_t *app, mc_ui_event_t *ev, uint32_t timeout_ms);

/* Memory within the quota from the manifest. NULL if the quota is used up. */
void *mc_gate_mem_alloc(mc_app_t *app, mc_gate_mem_t kind, size_t size);
void mc_gate_mem_free(mc_app_t *app, void *ptr);

#ifdef __cplusplus
}
#endif
