/* NFC: reads cards and tags (type, UID, NDEF content, memory blocks),
 * writes texts, links and contacts as NDEF, and lets the device act as a tag
 * that a phone reads (card emulation). Links on a card show as a QR code.
 * Talks to the OS only through the gate; NDEF through mc_ndef. */
#include <stdio.h>
#include <string.h>

#include "app_nfc.h"
#include "mc_ndef.h"
#include "nfc_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &nfc_texts, T_##id)

const mc_app_manifest_t app_nfc_manifest = {
    .id = "os.mosscode.nfc",
    .name = "NFC",
    .version = "0.2.0",
    .caps = MC_CAP_NFC,
    .psram_kib = 32,
    .stack_kib = 8,
    .icon = MC_ICON_WIFI, /* radio waves, as the NFC sign */
    .texts = &nfc_texts,
    .name_text = T_TITLE,
};

enum { MAX_ROOT = 48, MAX_TAPS = 48, PAGE_BLOCKS = 16, SCAN_MS = 300, MAX_RECORDS = 16 };

typedef enum {
    S_HOME,
    S_READ,       /* waiting for a card to read */
    S_TAG,        /* what the card holds */
    S_QR,         /* a link of the card as a QR code */
    S_MEM,        /* memory blocks */
    S_EDIT,       /* writing one block */
    S_WRITE,      /* the form for writing */
    S_WRITE_WAIT, /* waiting for the card to write to */
    S_EMU,        /* the form for emulating */
    S_EMU_RUN,    /* the device is a tag */
} screen_t;

typedef enum {
    A_READ = 1,
    A_WRITE,
    A_EMU,
    A_HOME,
    A_AGAIN,
    A_MEMORY,
    A_QR,
    A_TAG,
    A_BLOCK,
    A_PAGES,
    A_RELOAD,
    A_EDIT_GO,
    A_WRITE_GO,
    A_ERASE,
    A_WRITE_AGAIN,
    A_EMU_START,
    A_EMU_STOP,
} action_t;

/* Form fields: text, link, contact name, phone, mail. */
enum { F_TEXT, F_LINK, F_NAME, F_PHONE, F_MAIL, F_COUNT };
enum { K_TEXT, K_LINK, K_CONTACT };

typedef struct {
    mc_ui_id_t id;
    action_t action;
    int arg;
} tap_t;

typedef struct {
    mc_app_t *app;
    screen_t screen;
    bool foreground;
    mc_ui_id_t root[MAX_ROOT];
    int n_root;
    tap_t taps[MAX_TAPS];
    int n_taps;
    mc_ui_id_t status, kind, inputs[3], key, key_ab, confirm, emu_state, emu_reads;
    char status_shown[160]; /* E-paper: the status only changes when its text does */
    int input_field[3];

    mc_gate_nfc_tag_t tag;
    uint8_t ndef[MC_GATE_NFC_NDEF_MAX];
    size_t ndef_len;
    mc_err_t ndef_err;
    int qr_record;

    int mem_first, edit_block;
    mc_gate_nfc_key_t key_v;
    bool key_set;

    int form_kind;
    char form[F_COUNT][MC_UI_TEXTAREA_BUF]; /* the text may be long; the others are inputs */
    bool waiting, erase; /* S_WRITE_WAIT: still looking for the card; erase instead of write */
    uint8_t msg[MC_GATE_NFC_NDEF_MAX];
    size_t msg_len;
    uint8_t emu_state_shown;
    uint32_t emu_reads_shown;

    char line[MC_GATE_NFC_NDEF_MAX + 64];
    char work[MC_GATE_NFC_NDEF_MAX];
} nfc_t;

/* ---- page helpers ---------------------------------------------------------- */

static mc_ui_id_t add(nfc_t *p, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(p->app, parent, kind, text, &id) != MC_OK) {
        return 0;
    }
    if (parent == MC_UI_ROOT && p->n_root < MAX_ROOT) {
        p->root[p->n_root++] = id;
    }
    return id;
}

static void on_tap(nfc_t *p, mc_ui_id_t id, action_t action, int arg)
{
    if (id && p->n_taps < MAX_TAPS) {
        p->taps[p->n_taps++] = (tap_t){.id = id, .action = action, .arg = arg};
    }
}

static mc_ui_id_t button(nfc_t *p, const char *text, action_t action, int arg)
{
    mc_ui_id_t id = add(p, MC_UI_ROOT, MC_UI_BUTTON, text);
    on_tap(p, id, action, arg);
    return id;
}

static mc_ui_id_t row(nfc_t *p, mc_ui_id_t list, const char *text, const char *icon, action_t action, int arg)
{
    mc_ui_id_t id = add(p, list, MC_UI_LIST_ITEM, text);
    if (icon) {
        mc_gate_ui_set_icon(p->app, id, icon);
    }
    if (action) {
        on_tap(p, id, action, arg);
    }
    return id;
}

static void clear(nfc_t *p, screen_t screen)
{
    for (int i = 0; i < p->n_root; i++) {
        mc_gate_ui_remove(p->app, p->root[i]);
    }
    p->n_root = p->n_taps = 0;
    p->status = p->kind = p->key = p->key_ab = p->confirm = p->emu_state = p->emu_reads = 0;
    p->status_shown[0] = '\0';
    memset(p->inputs, 0, sizeof(p->inputs));
    p->screen = screen;
}

static void set_status(nfc_t *p, const char *text)
{
    if (p->status && strncmp(p->status_shown, text, sizeof(p->status_shown) - 1) != 0) {
        mc_text_copy(p->status_shown, sizeof(p->status_shown), text);
        mc_gate_ui_set_text(p->app, p->status, text);
    }
}

/* First tap asks, the second one acts. */
static bool confirmed(nfc_t *p, mc_ui_id_t id)
{
    if (p->confirm == id) {
        p->confirm = 0;
        return true;
    }
    p->confirm = id;
    mc_gate_ui_set_text(p->app, id, T(CONFIRM));
    return false;
}

static void num(char *buf, size_t size, unsigned long v)
{
    snprintf(buf, size, "%lu", v);
}

static const char *err_text(nfc_t *p, mc_err_t err)
{
    switch (err) {
    case MC_ERR_IO:
        return T(ERR_GONE);
    case MC_ERR_NOT_SUPPORTED:
        return T(ERR_UNSUPPORTED);
    case MC_ERR_DENIED:
        return T(ERR_DENIED);
    case MC_ERR_INVALID_STATE:
        return T(BUSY);
    default:
        mc_text_fmt(p->work, sizeof(p->work), T(ERR_OTHER), mc_err_name(err));
        return p->work;
    }
}

static void hex(char *out, size_t size, const uint8_t *b, size_t n, char sep)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 <= size; i++) {
        if (i && sep) {
            out[o++] = sep;
        }
        o += (size_t)snprintf(out + o, size - o, "%02X", b[i]);
    }
    out[o < size ? o : size - 1] = '\0';
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                                                                         : -1;
}

/* Hex digits (spaces and colons allowed) to bytes; the count, or -1. */
static int parse_hex(const char *s, uint8_t *out, size_t size)
{
    size_t n = 0;
    int hi = -1;
    for (; *s; s++) {
        if (*s == ' ' || *s == ':') {
            continue;
        }
        int d = hex_digit(*s);
        if (d < 0) {
            return -1;
        }
        if (hi < 0) {
            hi = d;
        } else {
            if (n >= size) {
                return -1;
            }
            out[n++] = (uint8_t)(hi << 4 | d);
            hi = -1;
        }
    }
    return hi < 0 ? (int)n : -1;
}

/* ---- home ------------------------------------------------------------------- */

static void show_home(nfc_t *p)
{
    clear(p, S_HOME);
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(TITLE));
    mc_gate_nfc_status_t st;
    if (mc_gate_nfc_status(p->app, &st) != MC_OK || !st.ready) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(NONE));
        return;
    }
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(INTRO));
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    row(p, list, T(MENU_READ), MC_ICON_SEARCH, A_READ, 0);
    row(p, list, T(MENU_WRITE), MC_ICON_EDIT, A_WRITE, 0);
    row(p, list, T(MENU_EMULATE), MC_ICON_SEND, A_EMU, 0);
    if (st.emu_state && !st.emu_mine) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(BUSY));
    }
}

/* ---- reading ---------------------------------------------------------------- */

static void show_read(nfc_t *p)
{
    clear(p, S_READ);
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(READ_TITLE));
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(READ_HINT));
    p->status = add(p, MC_UI_ROOT, MC_UI_TEXT, "");
    button(p, T(BACK), A_HOME, 0);
}

static const char *tech_name(uint8_t tech)
{
    static const char *const names[] = {"NFC", "NFC-A", "NFC-B", "FeliCa", "NFC-V"};
    return tech < sizeof(names) / sizeof(names[0]) ? names[tech] : names[0];
}

/* "Name · phone · mail" of a vCard. */
static void vcard_summary(const mc_ndef_record_t *rec, char *out, size_t size)
{
    static const char *const keys[] = {"FN", "TEL", "EMAIL"};
    size_t o = 0;
    out[0] = '\0';
    for (size_t k = 0; k < 3; k++) {
        size_t kl = strlen(keys[k]);
        const char *s = (const char *)rec->payload, *end = s + rec->payload_len;
        while (s < end) {
            const char *eol = memchr(s, '\n', (size_t)(end - s));
            const char *line_end = eol ? eol : end;
            /* "TEL:..." or "TEL;TYPE=cell:..." */
            if ((size_t)(line_end - s) > kl && strncmp(s, keys[k], kl) == 0 && (s[kl] == ':' || s[kl] == ';')) {
                const char *v = memchr(s, ':', (size_t)(line_end - s));
                if (v) {
                    v++;
                    size_t n = (size_t)(line_end - v);
                    while (n && (v[n - 1] == '\r' || v[n - 1] == ' ')) {
                        n--;
                    }
                    if (o && o + 4 < size) {
                        o += (size_t)snprintf(out + o, size - o, " · ");
                    }
                    if (o + n + 1 > size) {
                        n = size - o - 1;
                    }
                    memcpy(out + o, v, n);
                    o += n;
                    out[o] = '\0';
                }
                break;
            }
            s = eol ? eol + 1 : end;
        }
    }
}

/* Row text and icon for a record. */
static const char *record_row(nfc_t *p, const mc_ndef_record_t *rec, char *out, size_t size)
{
    char head[96], a[64], b[16];
    switch (mc_ndef_kind(rec)) {
    case MC_NDEF_TEXT: {
        char lang[8] = "";
        mc_ndef_text(rec, lang, sizeof(lang), p->work, sizeof(p->work));
        mc_text_fmt(head, sizeof(head), T(REC_TEXT), lang);
        snprintf(out, size, "%s\n%s", head, p->work);
        return MC_ICON_COMMENT;
    }
    case MC_NDEF_URI:
        mc_ndef_uri(rec, p->work, sizeof(p->work));
        snprintf(out, size, "%s\n%s", T(REC_URI), p->work);
        return MC_ICON_SEND;
    case MC_NDEF_VCARD:
        vcard_summary(rec, p->work, sizeof(p->work));
        snprintf(out, size, "%s\n%s", T(REC_VCARD), p->work);
        return MC_ICON_USER;
    case MC_NDEF_MIME: {
        size_t n = rec->type_len < sizeof(a) - 1 ? rec->type_len : sizeof(a) - 1;
        memcpy(a, rec->type, n);
        a[n] = '\0';
        num(b, sizeof(b), rec->payload_len);
        mc_text_fmt(out, size, T(REC_MIME), a, b);
        return MC_ICON_FILE;
    }
    case MC_NDEF_EMPTY:
        mc_text_copy(out, size, T(REC_EMPTY));
        return MC_ICON_FILE;
    default:
        num(b, sizeof(b), rec->payload_len);
        mc_text_fmt(out, size, T(REC_OTHER), b);
        return MC_ICON_FILE;
    }
}

static void show_tag(nfc_t *p)
{
    clear(p, S_TAG);
    const mc_gate_nfc_tag_t *t = &p->tag;
    add(p, MC_UI_ROOT, MC_UI_HEADING, t->name[0] ? t->name : tech_name(t->tech));
    char uid[40], info[160];
    hex(uid, sizeof(uid), t->uid, t->uid_len, ':');
    mc_text_fmt(info, sizeof(info), T(TAG_UID), uid);
    if (t->block_size) {
        char a[12], b[12], c[12], mem[96];
        num(a, sizeof(a), t->user_bytes);
        num(b, sizeof(b), t->blocks);
        num(c, sizeof(c), t->block_size);
        mc_text_fmt(mem, sizeof(mem), T(TAG_MEMORY), a, b, c);
        snprintf(p->line, sizeof(p->line), "%s · %s\n%s", tech_name(t->tech), info, mem);
    } else {
        snprintf(p->line, sizeof(p->line), "%s · %s", tech_name(t->tech), info);
    }
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->line);
    add(p, MC_UI_ROOT, MC_UI_DIVIDER, T(TAG_CONTENT));

    if (p->ndef_err == MC_OK) {
        mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        size_t pos = 0;
        mc_ndef_record_t rec;
        for (int i = 0; i < MAX_RECORDS && mc_ndef_next(p->ndef, p->ndef_len, &pos, &rec) == MC_OK; i++) {
            const char *icon = record_row(p, &rec, p->line, sizeof(p->line));
            bool link = mc_ndef_kind(&rec) == MC_NDEF_URI;
            row(p, list, p->line, icon, link ? A_QR : 0, i);
        }
    } else if (p->ndef_err == MC_ERR_NOT_FOUND) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(TAG_NO_NDEF));
    } else if (p->ndef_err == MC_ERR_NOT_SUPPORTED) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(TAG_NO_NDEF_SUPPORT));
    } else {
        add(p, MC_UI_ROOT, MC_UI_TEXT, err_text(p, p->ndef_err));
    }
    if (t->block_size) {
        button(p, T(TAG_MEMORY_BUTTON), A_MEMORY, 0);
    }
    button(p, T(TAG_AGAIN), A_AGAIN, 0);
    button(p, T(BACK), A_HOME, 0);
}

static void show_qr(nfc_t *p, int index)
{
    size_t pos = 0;
    mc_ndef_record_t rec;
    for (int i = 0; mc_ndef_next(p->ndef, p->ndef_len, &pos, &rec) == MC_OK; i++) {
        if (i == index) {
            break;
        }
    }
    if (mc_ndef_kind(&rec) != MC_NDEF_URI || mc_ndef_uri(&rec, p->work, sizeof(p->work)) != MC_OK) {
        return;
    }
    clear(p, S_QR);
    p->qr_record = index;
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(REC_URI));
    add(p, MC_UI_ROOT, MC_UI_QR, p->work);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->work);
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(QR_HINT));
    button(p, T(BACK), A_TAG, 0);
}

/* A card came: read its content, then show it. */
static void tag_found(nfc_t *p)
{
    p->ndef_len = 0;
    p->ndef_err = mc_gate_nfc_ndef_read(p->app, p->ndef, sizeof(p->ndef), &p->ndef_len);
    p->key_set = false;
    memset(&p->key_v, 0, sizeof(p->key_v));
    p->mem_first = 0;
    show_tag(p);
}

/* ---- memory ----------------------------------------------------------------- */

static bool block_protected(const mc_gate_nfc_tag_t *t, int block)
{
    if (t->family == 1) { /* NTAG/Ultralight: UID, lock, capability, config */
        return block < 4 || block >= 4 + t->user_bytes / 4;
    }
    if (t->family == 2) { /* Classic: manufacturer block, sector trailers */
        return block == 0 || (block < 128 ? block % 4 == 3 : (block - 128) % 16 == 15);
    }
    return t->family != 4;
}

static const mc_gate_nfc_key_t *key_of(nfc_t *p)
{
    return p->tag.family == 2 && p->key_set ? &p->key_v : NULL;
}

/* Hex and the printable characters of a block. */
static void block_line(const uint8_t *b, size_t n, char *out, size_t size)
{
    char h[3 * MC_GATE_NFC_BLOCK_MAX + 8];
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < sizeof(h); i++) {
        if (i && i % 4 == 0) {
            h[o++] = ' ';
        }
        o += (size_t)snprintf(h + o, sizeof(h) - o, "%02X", b[i]);
    }
    h[o] = '\0';
    char a[40];
    size_t k = 0, printable = 0;
    for (size_t i = 0; i < n && k + 1 < sizeof(a); i++) {
        bool p = b[i] > 0x20 && b[i] < 0x7F;
        printable += p;
        a[k++] = p || b[i] == 0x20 ? (char)b[i] : '.';
    }
    a[k] = '\0';
    if (printable) {
        snprintf(out, size, "%s · %s", h, a);
    } else {
        snprintf(out, size, "%s", h); /* only dots: leave them out */
    }
}

static void show_mem(nfc_t *p)
{
    clear(p, S_MEM);
    const mc_gate_nfc_tag_t *t = &p->tag;
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(MEM_TITLE));
    if (t->family == 2) {
        p->key = add(p, MC_UI_ROOT, MC_UI_INPUT, T(MEM_KEY));
        if (p->key_set) {
            char k[16];
            hex(k, sizeof(k), p->key_v.key, 6, 0);
            mc_gate_ui_set_text(p->app, p->key, k);
        }
        p->key_ab = add(p, MC_UI_ROOT, MC_UI_CHOICE, T(MEM_KEY_AB));
        mc_gate_ui_set_value(p->app, p->key_ab, p->key_v.key_b ? 1 : 0);
    }
    int last = p->mem_first + PAGE_BLOCKS;
    if (last > t->blocks) {
        last = t->blocks;
    }
    char a[12], b[12], c[12];
    num(a, sizeof(a), (unsigned long)p->mem_first);
    num(b, sizeof(b), (unsigned long)(last - 1));
    num(c, sizeof(c), t->blocks);
    mc_text_fmt(p->line, sizeof(p->line), T(MEM_RANGE), a, b, c);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->line);
    if (t->blocks > PAGE_BLOCKS) {
        mc_ui_id_t chips = add(p, MC_UI_ROOT, MC_UI_CHIPS, T(MEM_PAGES));
        on_tap(p, chips, A_PAGES, 0);
    }
    p->status = add(p, MC_UI_ROOT, MC_UI_TEXT, "");
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    uint8_t data[MC_GATE_NFC_BLOCK_MAX];
    for (int blk = p->mem_first; blk < last; blk++) {
        char head[48], body[160];
        num(a, sizeof(a), (unsigned long)blk);
        mc_text_fmt(head, sizeof(head), T(MEM_BLOCK), a);
        size_t got = 0;
        mc_err_t err = mc_gate_nfc_block_read(p->app, (uint32_t)blk, key_of(p), data, sizeof(data), &got);
        if (err == MC_OK) {
            block_line(data, got, body, sizeof(body));
        } else {
            mc_text_copy(body, sizeof(body), err == MC_ERR_DENIED ? T(MEM_DENIED) : T(MEM_ERROR));
        }
        bool prot = block_protected(t, blk);
        snprintf(p->line, sizeof(p->line), "%s%s%s\n%s", head, prot ? " · " : "", prot ? T(MEM_PROTECTED) : "",
                 body);
        row(p, list, p->line, prot ? MC_ICON_LOCK : NULL, A_BLOCK, blk);
        if (err == MC_ERR_IO) {
            set_status(p, T(ERR_GONE));
            break; /* the card is gone: no use asking for the rest */
        }
    }
    button(p, T(MEM_RELOAD), A_RELOAD, 0);
    button(p, T(BACK), A_TAG, 0);
}

static void show_edit(nfc_t *p, int block)
{
    char a[12];
    num(a, sizeof(a), (unsigned long)block);
    if (block_protected(&p->tag, block)) {
        mc_text_fmt(p->line, sizeof(p->line), T(MEM_PROTECTED_HINT), a);
        set_status(p, p->line);
        return;
    }
    clear(p, S_EDIT);
    p->edit_block = block;
    mc_text_fmt(p->line, sizeof(p->line), T(MEM_EDIT_TITLE), a);
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->line);
    num(a, sizeof(a), p->tag.block_size);
    mc_text_fmt(p->line, sizeof(p->line), T(MEM_EDIT_HINT), a);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->line);
    p->inputs[0] = add(p, MC_UI_ROOT, MC_UI_INPUT, "");
    uint8_t data[MC_GATE_NFC_BLOCK_MAX];
    size_t got = 0;
    if (mc_gate_nfc_block_read(p->app, (uint32_t)block, key_of(p), data, sizeof(data), &got) == MC_OK) {
        char h[2 * MC_GATE_NFC_BLOCK_MAX + 1];
        hex(h, sizeof(h), data, got, 0);
        mc_gate_ui_set_text(p->app, p->inputs[0], h);
    }
    p->status = add(p, MC_UI_ROOT, MC_UI_TEXT, "");
    button(p, T(WRITE_GO), A_EDIT_GO, 0);
    button(p, T(BACK), A_MEMORY, 0);
}

static void edit_go(nfc_t *p, mc_ui_id_t id)
{
    char text[MC_UI_INPUT_BUF] = "";
    uint8_t data[MC_GATE_NFC_BLOCK_MAX];
    mc_gate_ui_get_text(p->app, p->inputs[0], text, sizeof(text));
    int n = parse_hex(text, data, sizeof(data));
    char a[12];
    if (n != p->tag.block_size) {
        num(a, sizeof(a), (unsigned long)p->tag.block_size * 2);
        mc_text_fmt(p->line, sizeof(p->line), T(MEM_EDIT_BAD), a);
        set_status(p, p->line);
        return;
    }
    if (!confirmed(p, id)) {
        return;
    }
    mc_gate_ui_set_text(p->app, id, T(WRITE_GO));
    mc_err_t err = mc_gate_nfc_block_write(p->app, (uint32_t)p->edit_block, key_of(p), data, (size_t)n);
    num(a, sizeof(a), (unsigned long)p->edit_block);
    mc_text_fmt(p->line, sizeof(p->line), T(MEM_WRITTEN), a);
    set_status(p, err == MC_OK ? p->line : err_text(p, err));
}

static void key_changed(nfc_t *p)
{
    char text[MC_UI_INPUT_BUF] = "";
    mc_gate_ui_get_text(p->app, p->key, text, sizeof(text));
    uint8_t k[6];
    int n = parse_hex(text, k, sizeof(k));
    if (text[0] == '\0') {
        p->key_set = false;
    } else if (n == 6) {
        memcpy(p->key_v.key, k, 6);
        p->key_set = true;
    } else {
        mc_text_fmt(p->line, sizeof(p->line), T(MEM_EDIT_BAD), "12");
        set_status(p, p->line);
        return;
    }
    if (!p->key_set) { /* the default key, as A or B */
        memset(p->key_v.key, 0xFF, 6);
        p->key_set = p->key_v.key_b;
    }
    show_mem(p);
}

/* ---- the form: text, link or contact ------------------------------------------ */

/* The form is kept between starts: its kind and each field under its own key. */
static void form_load(nfc_t *p)
{
    uint8_t kind = K_TEXT;
    size_t len = sizeof(kind);
    if (mc_gate_kv_get(p->app, "form_kind", &kind, &len) == MC_OK && len == 1) {
        p->form_kind = kind <= K_CONTACT ? kind : K_TEXT;
    }
    for (int f = 0; f < F_COUNT; f++) {
        char key[8] = "form_0";
        key[5] = (char)('0' + f);
        len = sizeof(p->form[f]) - 1;
        if (mc_gate_kv_get(p->app, key, p->form[f], &len) == MC_OK) {
            p->form[f][len] = '\0';
        } else {
            p->form[f][0] = '\0';
        }
    }
}

static void form_save(nfc_t *p)
{
    uint8_t kind = (uint8_t)p->form_kind;
    mc_gate_kv_set(p->app, "form_kind", &kind, 1);
    for (int f = 0; f < F_COUNT; f++) {
        char key[8] = "form_0";
        key[5] = (char)('0' + f);
        mc_gate_kv_set(p->app, key, p->form[f], strlen(p->form[f]));
    }
}

/* Takes the inputs of the shown form into p->form. */
static void form_take(nfc_t *p)
{
    for (int i = 0; i < 3; i++) {
        if (p->inputs[i]) {
            mc_gate_ui_get_text(p->app, p->inputs[i], p->form[p->input_field[i]], sizeof(p->form[0]));
        }
    }
}

static void form_input(nfc_t *p, int slot, int field, const char *placeholder)
{
    p->inputs[slot] = add(p, MC_UI_ROOT, field == F_TEXT ? MC_UI_TEXTAREA : MC_UI_INPUT, placeholder);
    p->input_field[slot] = field;
    if (p->form[field][0]) {
        mc_gate_ui_set_text(p->app, p->inputs[slot], p->form[field]);
    }
}

static void show_form(nfc_t *p, screen_t screen)
{
    clear(p, screen);
    bool emu = screen == S_EMU;
    add(p, MC_UI_ROOT, MC_UI_HEADING, emu ? T(EMU_TITLE) : T(WRITE_TITLE));
    if (emu) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(EMU_HINT));
    }
    p->kind = add(p, MC_UI_ROOT, MC_UI_CHOICE, T(FORM_KIND));
    mc_gate_ui_set_value(p->app, p->kind, p->form_kind);
    if (p->form_kind == K_TEXT) {
        form_input(p, 0, F_TEXT, T(FORM_TEXT));
    } else if (p->form_kind == K_LINK) {
        form_input(p, 0, F_LINK, T(FORM_LINK));
    } else {
        form_input(p, 0, F_NAME, T(FORM_NAME));
        form_input(p, 1, F_PHONE, T(FORM_PHONE));
        form_input(p, 2, F_MAIL, T(FORM_MAIL));
    }
    p->status = add(p, MC_UI_ROOT, MC_UI_TEXT, "");
    if (emu) {
        button(p, T(EMU_START), A_EMU_START, 0);
    } else {
        button(p, T(WRITE_GO), A_WRITE_GO, 0);
        button(p, T(WRITE_ERASE), A_ERASE, 0);
    }
    button(p, T(BACK), A_HOME, 0);
}

/* The NDEF message of the form into p->msg; false (with a hint) if empty or too long. */
static bool form_message(nfc_t *p, size_t max)
{
    form_take(p);
    mc_ndef_writer_t w;
    mc_ndef_writer_init(&w, p->msg, sizeof(p->msg));
    mc_err_t err = MC_ERR_INVALID_ARG;
    if (p->form_kind == K_TEXT && p->form[F_TEXT][0]) {
        char lang[MC_GATE_LANG_CODE_MAX] = "";
        mc_gate_lang_get(p->app, lang, sizeof(lang));
        err = mc_ndef_add_text(&w, lang[0] ? lang : "de", p->form[F_TEXT]);
    } else if (p->form_kind == K_LINK && p->form[F_LINK][0]) {
        err = mc_ndef_add_uri(&w, p->form[F_LINK]);
    } else if (p->form_kind == K_CONTACT && (p->form[F_NAME][0] || p->form[F_PHONE][0] || p->form[F_MAIL][0])) {
        int n = snprintf(p->work, sizeof(p->work), "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:%s\r\n", p->form[F_NAME]);
        if (p->form[F_PHONE][0]) {
            n += snprintf(p->work + n, sizeof(p->work) - (size_t)n, "TEL:%s\r\n", p->form[F_PHONE]);
        }
        if (p->form[F_MAIL][0]) {
            n += snprintf(p->work + n, sizeof(p->work) - (size_t)n, "EMAIL:%s\r\n", p->form[F_MAIL]);
        }
        n += snprintf(p->work + n, sizeof(p->work) - (size_t)n, "END:VCARD\r\n");
        err = mc_ndef_add_mime(&w, "text/vcard", p->work, (size_t)n);
    } else {
        set_status(p, T(FORM_EMPTY));
        return false;
    }
    if (err != MC_OK || w.len > max) {
        char a[12], b[12];
        num(a, sizeof(a), err == MC_OK ? w.len : sizeof(p->msg) + 1);
        num(b, sizeof(b), max);
        mc_text_fmt(p->line, sizeof(p->line), T(FORM_TOO_LONG), a, b);
        set_status(p, p->line);
        return false;
    }
    p->msg_len = w.len;
    form_save(p);
    return true;
}

/* ---- writing ---------------------------------------------------------------- */

static void show_write_wait(nfc_t *p, const char *result)
{
    clear(p, S_WRITE_WAIT);
    p->waiting = result == NULL;
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->erase ? T(WRITE_ERASE) : T(WRITE_TITLE));
    p->status = add(p, MC_UI_ROOT, MC_UI_TEXT, result ? result : T(WRITE_WAIT));
    if (result) {
        button(p, T(TAG_AGAIN), A_WRITE_AGAIN, 0);
    }
    button(p, T(BACK), A_WRITE, 0);
}

static void write_to(nfc_t *p, const mc_gate_nfc_tag_t *tag)
{
    mc_err_t err = mc_gate_nfc_ndef_write(p->app, p->msg, p->msg_len);
    char a[12], b[12];
    if (err == MC_OK) {
        mc_text_fmt(p->line, sizeof(p->line), p->erase ? T(WRITE_ERASED) : T(WRITE_DONE), tag->name);
    } else if (err == MC_ERR_FULL) {
        num(a, sizeof(a), p->msg_len);
        num(b, sizeof(b), tag->user_bytes > 5 ? tag->user_bytes - 5u : 0u);
        mc_text_fmt(p->line, sizeof(p->line), T(ERR_FULL), a, b);
    } else {
        mc_text_copy(p->line, sizeof(p->line), err_text(p, err));
    }
    show_write_wait(p, p->line);
}

/* ---- emulating -------------------------------------------------------------- */

static void emu_update(nfc_t *p)
{
    mc_gate_nfc_status_t st;
    if (mc_gate_nfc_status(p->app, &st) != MC_OK) {
        return;
    }
    if (!st.emu_mine) {
        show_form(p, S_EMU); /* ended elsewhere */
        return;
    }
    if (st.emu_state != p->emu_state_shown) { /* E-paper: only what changed */
        p->emu_state_shown = st.emu_state;
        mc_gate_ui_set_text(p->app, p->emu_state, st.emu_state == 2 ? T(EMU_ACTIVE) : T(EMU_WAITING));
    }
    if (st.emu_reads != p->emu_reads_shown) {
        p->emu_reads_shown = st.emu_reads;
        char a[12];
        num(a, sizeof(a), st.emu_reads);
        mc_text_fmt(p->line, sizeof(p->line), T(EMU_READS), a);
        mc_gate_ui_set_text(p->app, p->emu_reads, p->line);
    }
}

static void emu_start(nfc_t *p)
{
    if (!form_message(p, MC_GATE_NFC_EMU_MAX)) {
        return;
    }
    mc_err_t err = mc_gate_nfc_emulate(p->app, p->msg, p->msg_len);
    if (err != MC_OK) {
        set_status(p, err_text(p, err));
        return;
    }
    clear(p, S_EMU_RUN);
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(EMU_TITLE));
    size_t pos = 0;
    mc_ndef_record_t rec;
    if (mc_ndef_next(p->msg, p->msg_len, &pos, &rec) == MC_OK) {
        mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        const char *icon = record_row(p, &rec, p->line, sizeof(p->line));
        row(p, list, p->line, icon, 0, 0);
    }
    p->emu_state = add(p, MC_UI_ROOT, MC_UI_HEADING, T(EMU_WAITING));
    p->emu_reads = add(p, MC_UI_ROOT, MC_UI_TEXT, "");
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(EMU_ENDS));
    button(p, T(EMU_STOP), A_EMU_STOP, 0);
    p->emu_state_shown = 1;
    p->emu_reads_shown = UINT32_MAX;
    emu_update(p);
}

/* ---- events ----------------------------------------------------------------- */

static bool scanning(const nfc_t *p)
{
    return p->foreground && (p->screen == S_READ || (p->screen == S_WRITE_WAIT && p->waiting));
}

static void tick(nfc_t *p)
{
    if (p->screen == S_EMU_RUN) {
        emu_update(p);
        return;
    }
    if (!scanning(p)) {
        return;
    }
    mc_gate_nfc_tag_t tag;
    mc_err_t err = mc_gate_nfc_scan(p->app, SCAN_MS, &tag);
    if (err == MC_ERR_NOT_FOUND) {
        return;
    }
    if (err != MC_OK) {
        set_status(p, err_text(p, err));
        return;
    }
    if (p->screen == S_READ) {
        p->tag = tag;
        tag_found(p);
    } else {
        write_to(p, &tag);
    }
}

static void click(nfc_t *p, mc_ui_id_t id, int value)
{
    if (p->confirm && p->confirm != id) {
        p->confirm = 0; /* another tap: the question is off (its text stays until the page changes) */
    }
    for (int i = 0; i < p->n_taps; i++) {
        tap_t t = p->taps[i];
        if (t.id != id) {
            continue;
        }
        switch (t.action) {
        case A_READ:
        case A_AGAIN:
            show_read(p);
            break;
        case A_WRITE:
            if (p->screen == S_WRITE_WAIT) {
                p->erase = false;
            }
            show_form(p, S_WRITE);
            break;
        case A_EMU:
            show_form(p, S_EMU);
            break;
        case A_HOME:
            if (p->screen == S_WRITE || p->screen == S_EMU) {
                form_take(p);
            }
            show_home(p);
            break;
        case A_MEMORY:
            show_mem(p);
            break;
        case A_QR:
            show_qr(p, t.arg);
            break;
        case A_TAG:
            show_tag(p);
            break;
        case A_BLOCK:
            show_edit(p, t.arg);
            break;
        case A_PAGES: {
            int first = p->mem_first + (value == 0 ? -PAGE_BLOCKS : PAGE_BLOCKS);
            if (first >= 0 && first < p->tag.blocks) {
                p->mem_first = first;
                show_mem(p);
            }
            break;
        }
        case A_RELOAD:
            show_mem(p);
            break;
        case A_EDIT_GO:
            edit_go(p, id);
            break;
        case A_WRITE_GO:
            p->erase = false;
            if (form_message(p, MC_GATE_NFC_NDEF_MAX)) {
                show_write_wait(p, NULL);
            }
            break;
        case A_ERASE: {
            if (!confirmed(p, id)) {
                break;
            }
            form_take(p);
            mc_ndef_writer_t w;
            mc_ndef_writer_init(&w, p->msg, sizeof(p->msg));
            mc_ndef_add(&w, MC_NDEF_TNF_EMPTY, NULL, 0, NULL, 0);
            p->msg_len = w.len;
            p->erase = true;
            show_write_wait(p, NULL);
            break;
        }
        case A_WRITE_AGAIN:
            show_write_wait(p, NULL);
            break;
        case A_EMU_START:
            emu_start(p);
            break;
        case A_EMU_STOP:
            mc_gate_nfc_emulate_stop(p->app);
            show_form(p, S_EMU);
            break;
        }
        return;
    }
}

static void change(nfc_t *p, mc_ui_id_t id, int value)
{
    if (id == p->kind && value >= K_TEXT && value <= K_CONTACT) {
        form_take(p);
        p->form_kind = value;
        show_form(p, p->screen);
    } else if (id == p->key) {
        key_changed(p);
    } else if (id == p->key_ab) {
        p->key_v.key_b = value ? 1 : 0;
        if (!p->key_set) {
            memset(p->key_v.key, 0xFF, 6);
        }
        p->key_set = true;
        show_mem(p);
    }
}

mc_err_t app_nfc_main(mc_app_t *app)
{
    s_app = app;
    nfc_t *p = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, sizeof(*p));
    if (!p) {
        return MC_ERR_NO_MEM;
    }
    memset(p, 0, sizeof(*p));
    p->app = app;
    p->foreground = true;
    form_load(p);
    show_home(p);
    if (!p->n_root) {
        mc_gate_mem_free(app, p);
        return MC_OK; /* no UI (tests without a display) */
    }

    mc_err_t err = MC_OK;
    for (;;) {
        uint32_t wait = scanning(p) ? 50 : p->screen == S_EMU_RUN ? 500 : MC_UI_WAIT_FOREVER;
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, wait);
        if (err == MC_ERR_TIMEOUT) {
            tick(p);
            err = MC_OK;
            continue;
        }
        if (err != MC_OK || ev.kind == MC_UI_EV_QUIT) {
            break;
        }
        if (ev.kind == MC_UI_EV_BACKGROUND || ev.kind == MC_UI_EV_FOREGROUND) {
            p->foreground = ev.kind == MC_UI_EV_FOREGROUND;
        } else if (ev.kind == MC_UI_EV_CLICK) {
            click(p, ev.id, ev.value);
        } else if (ev.kind == MC_UI_EV_CHANGE) {
            change(p, ev.id, ev.value);
        }
    }
    mc_gate_mem_free(app, p);
    return err;
}
