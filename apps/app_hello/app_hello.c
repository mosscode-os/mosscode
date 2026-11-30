#include <stdio.h>

#include "app_hello.h"
#include "hello_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &hello_texts, T_##id)

const mc_app_manifest_t app_hello_manifest = {
    .id = "os.mosscode.hello",
    .name = "Hallo",
    .version = "0.3.0",
    .caps = MC_CAP_NOTIFY,
    .psram_kib = 4,
    .internal_kib = 0,
    .stack_kib = 4,
    .icon = MC_ICON_SMILE,
    .texts = &hello_texts,
    .name_text = T_TITLE,
};

enum { MSG_LEN = 64 };

/* Counts the starts in the app's own store. */
static mc_err_t count_start(mc_app_t *app, uint32_t *starts)
{
    size_t len = sizeof(*starts);
    mc_err_t err = mc_gate_kv_get(app, "starts", starts, &len);
    if (err == MC_ERR_NOT_FOUND) {
        *starts = 0;
    } else if (err != MC_OK || len != sizeof(*starts)) {
        return err != MC_OK ? err : MC_ERR_IO;
    }
    (*starts)++;
    return mc_gate_kv_set(app, "starts", starts, sizeof(*starts));
}

/* Page: heading, start counter, a button that sends a notification, a switch
 * that adds the start number, a progress bar of greetings. */
static mc_err_t run_page(mc_app_t *app, uint32_t starts, char *msg)
{
    mc_ui_id_t info, send, number, bar, card;
    mc_err_t err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_HEADING, T(TITLE), NULL);
    if (err != MC_OK) {
        return err;
    }
    char num[16];
    snprintf(num, sizeof(num), "%u", (unsigned)starts);
    mc_text_fmt(msg, MSG_LEN, T(START), num);
    if ((err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &card)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_TEXT, msg, &info)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_SWITCH, T(WITH_NUMBER), &number)) != MC_OK ||
        (err = mc_gate_ui_add(app, card, MC_UI_PROGRESS, NULL, &bar)) != MC_OK ||
        (err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_BUTTON, T(SEND), &send)) != MC_OK ||
        (err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "moos", NULL)) != MC_OK) {
        return err;
    }
    mc_gate_ui_set_icon(app, number, MC_ICON_HASHTAG);
    mc_gate_ui_set_icon(app, send, MC_ICON_BELL);
    mc_gate_ui_set_value(app, number, 1);

    int sent = 0;
    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, MC_UI_WAIT_FOREVER);
        if (err != MC_OK) {
            return err;
        }
        if (ev.kind == MC_UI_EV_QUIT) {
            return MC_OK;
        }
        if (ev.kind == MC_UI_EV_CLICK && ev.id == send) {
            int32_t with_number = 0;
            mc_gate_ui_get_value(app, number, &with_number);
            sent++;
            char sent_s[16];
            snprintf(sent_s, sizeof(sent_s), "%d", sent);
            if (with_number) {
                mc_text_fmt(msg, MSG_LEN, T(GREET_NUMBERED), sent_s, num);
            } else {
                mc_text_fmt(msg, MSG_LEN, T(GREET), sent_s);
            }
            mc_gate_notify_post(app, msg);
            mc_text_fmt(msg, MSG_LEN, T(SENT), sent_s);
            mc_gate_ui_set_text(app, info, msg);
            mc_gate_ui_set_value(app, bar, sent * 10 > 100 ? 100 : sent * 10);
        }
    }
}

mc_err_t app_hello_main(mc_app_t *app)
{
    s_app = app;
    uint32_t starts = 0;
    mc_err_t err = count_start(app, &starts);
    if (err != MC_OK) {
        return err;
    }

    char *msg = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, MSG_LEN);
    if (!msg) {
        return MC_ERR_NO_MEM;
    }
    char num[16];
    snprintf(num, sizeof(num), "%u", (unsigned)starts);
    mc_text_fmt(msg, MSG_LEN, T(GREET_START), num);
    err = mc_gate_notify_post(app, msg);

    /* Without a display the greeting is all the app does. */
    if (err == MC_OK) {
        err = run_page(app, starts, msg);
        if (err == MC_ERR_NOT_SUPPORTED) {
            err = MC_OK;
        }
    }
    mc_gate_mem_free(app, msg);
    return err;
}
