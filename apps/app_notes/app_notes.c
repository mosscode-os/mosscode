/* Notes: a short list of notes, stored in the app's own store. New notes
 * come in through the OS keyboard; tapping a note ticks it off (removes it). */
#include <string.h>

#include "app_notes.h"
#include "notes_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &notes_texts, T_##id)

const mc_app_manifest_t app_notes_manifest = {
    .id = "os.mosscode.notes",
    .name = "Notizen",
    .version = "0.2.0",
    .caps = 0,
    .psram_kib = 16,
    .stack_kib = 6,
    .icon = MC_ICON_EDIT,
    .texts = &notes_texts,
    .name_text = T_TITLE,
};

enum { MAX_NOTES = 20, NOTE_LEN = MC_UI_INPUT_BUF };

typedef struct {
    mc_app_t *app;
    char notes[MAX_NOTES][NOTE_LEN]; /* newest first */
    int count;
    mc_ui_id_t input, empty, list;
    mc_ui_id_t items[MAX_NOTES];
    char blob[MAX_NOTES * NOTE_LEN]; /* stored form, see load() */
    char text[NOTE_LEN];             /* text from the input */
} notes_t;

/* Stored as one blob: the notes one after another, each with its NUL. */
static void load(notes_t *n)
{
    char *blob = n->blob;
    size_t len = sizeof(n->blob);
    n->count = 0;
    if (mc_gate_kv_get(n->app, "list", blob, &len) != MC_OK) {
        return;
    }
    size_t pos = 0;
    while (pos < len && n->count < MAX_NOTES) {
        size_t l = strnlen(blob + pos, len - pos);
        if (l == 0 || l >= NOTE_LEN || pos + l >= len) {
            break;
        }
        memcpy(n->notes[n->count++], blob + pos, l + 1);
        pos += l + 1;
    }
}

static void save(notes_t *n)
{
    char *blob = n->blob;
    size_t len = 0;
    for (int i = 0; i < n->count; i++) {
        size_t l = strlen(n->notes[i]) + 1;
        memcpy(blob + len, n->notes[i], l);
        len += l;
    }
    if (len == 0) {
        blob[0] = '\0'; /* the store needs at least one byte */
        len = 1;
    }
    mc_gate_kv_set(n->app, "list", blob, len);
}

static void show(notes_t *n)
{
    if (n->list) {
        mc_gate_ui_remove(n->app, n->list);
    }
    mc_gate_ui_set_text(n->app, n->empty, n->count ? T(HINT) : T(EMPTY));
    mc_gate_ui_add(n->app, MC_UI_ROOT, MC_UI_LIST, NULL, &n->list);
    for (int i = 0; i < n->count; i++) {
        mc_gate_ui_add(n->app, n->list, MC_UI_LIST_ITEM, n->notes[i], &n->items[i]);
        mc_gate_ui_set_icon(n->app, n->items[i], MC_ICON_CHECK);
    }
}

static void add_note(notes_t *n, const char *text)
{
    while (*text == ' ') {
        text++;
    }
    if (!*text) {
        return;
    }
    int keep = n->count < MAX_NOTES ? n->count : MAX_NOTES - 1;
    memmove(n->notes[1], n->notes[0], (size_t)keep * NOTE_LEN);
    strncpy(n->notes[0], text, NOTE_LEN - 1);
    n->notes[0][NOTE_LEN - 1] = '\0';
    n->count = keep + 1;
}

static void remove_note(notes_t *n, int i)
{
    memmove(n->notes[i], n->notes[i + 1], (size_t)(n->count - i - 1) * NOTE_LEN);
    n->count--;
}

mc_err_t app_notes_main(mc_app_t *app)
{
    s_app = app;
    notes_t *n = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, sizeof(*n));
    if (!n) {
        return MC_ERR_NO_MEM;
    }
    memset(n, 0, sizeof(*n));
    n->app = app;
    load(n);

    mc_err_t err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_HEADING, T(TITLE), NULL);
    if (err == MC_OK) {
        err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_INPUT, T(INPUT), &n->input);
    }
    if (err == MC_OK) {
        err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &n->empty);
    }
    if (err != MC_OK) {
        mc_gate_mem_free(app, n);
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    show(n);

    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, MC_UI_WAIT_FOREVER);
        if (err != MC_OK || ev.kind == MC_UI_EV_QUIT) {
            break;
        }
        if (ev.kind == MC_UI_EV_CHANGE && ev.id == n->input) {
            if (mc_gate_ui_get_text(app, n->input, n->text, sizeof(n->text)) == MC_OK) {
                add_note(n, n->text);
                save(n);
                mc_gate_ui_set_text(app, n->input, "");
                show(n);
            }
        } else if (ev.kind == MC_UI_EV_CLICK) {
            for (int i = 0; i < n->count; i++) {
                if (n->items[i] == ev.id) {
                    remove_note(n, i);
                    save(n);
                    show(n);
                    break;
                }
            }
        }
    }
    mc_gate_mem_free(app, n);
    return err == MC_OK ? MC_OK : err;
}
