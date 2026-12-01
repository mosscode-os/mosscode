/* Keyboard layouts: parser, widths, choice, packs. */
#include "mc_kbd.h"
#include "mc_settings.h"
#include "mc_test.h"

static mc_err_t parse(const char *txt, mc_kbd_layout_t *l)
{
    char err[64];
    return mc_kbd_parse(txt, strlen(txt), l, err, sizeof(err));
}

static const char PL[] = "# Polish\n"
                         "extra=ąę\n"
                         "[lower]\n"
                         "q w e r t y u i o p\n"
                         "a s d f g h j k l\n"
                         "{shift} z x c v b n m {bksp}\n"
                         "{sym} {extra} , {space} . {enter}\n"
                         "[upper]\n"
                         "Q W E R T Y U I O P\n"
                         "A S D F G H J K L\n"
                         "{shift} Z X C V B N M {bksp}\n"
                         "{sym} {extra} , {space} . {enter}\n"
                         "[extra]\r\n"
                         "ą ć ę ł ń ó ś ź ż\n"
                         "{abc} {space} {bksp}\n";

static int s_reads, s_calls;

static mc_err_t src_size(void *ctx, const char *code, const char *file, uint32_t *size)
{
    (void)ctx;
    (void)code;
    if (strcmp(file, "layout.txt") != 0) {
        return MC_ERR_NOT_FOUND;
    }
    *size = (uint32_t)strlen(PL);
    return MC_OK;
}

static mc_err_t src_read(void *ctx, const char *code, const char *file, void *buf, size_t size)
{
    (void)ctx;
    (void)code;
    (void)file;
    s_reads++;
    memcpy(buf, PL, size);
    return MC_OK;
}

static void on_change(void *ctx)
{
    (void)ctx;
    s_calls++;
}

void test_kbd_parse(void)
{
    mc_kbd_layout_t l;
    CHECK_EQ(parse(PL, &l), MC_OK);
    CHECK(l.has[MC_KBD_EXTRA] && l.has[MC_KBD_SYMBOLS]); /* symbols built in */
    CHECK_STR(l.extra_label, "ąę");
    const mc_kbd_layer_t *lo = &l.layer[MC_KBD_LOWER];
    CHECK_EQ(lo->rows, 4);
    CHECK_EQ(lo->units, 20);
    CHECK_EQ(lo->row[1].pad_left + lo->row[1].pad_right, 2); /* 9 letters, centred */
    CHECK_EQ(lo->row[3].keys[3].kind, MC_KBD_KEY_SPACE);
    CHECK_EQ(lo->row[3].keys[3].units, 20 - 3 - 3 - 2 - 2 - 3);
    CHECK_STR(l.layer[MC_KBD_EXTRA].row[0].keys[3].text, "ł");

    /* The built-in German layout keeps the geometry of the old keyboard
     * (the simulator demo taps by coordinates). */
    static const char DE[] = "[lower]\nq w e r t z u i o p ü\na s d f g h j k l ö ä\n"
                             "{shift} y x c v b n m ß {bksp}\n{sym} , {space} . {enter}\n"
                             "[upper]\nQ W E R T Z U I O P Ü\nA S D F G H J K L Ö Ä\n"
                             "{shift} Y X C V B N M ß {bksp}\n{sym} , {space} . {enter}\n";
    CHECK_EQ(parse(DE, &l), MC_OK);
    CHECK_EQ(l.layer[MC_KBD_LOWER].units, 22);
    CHECK_EQ(l.layer[MC_KBD_LOWER].row[2].keys[0].units, 3);
    CHECK_EQ(l.layer[MC_KBD_LOWER].row[3].keys[2].units, 12);

    static const char *const bad[] = {
        "[upper]\nA {bksp} {enter}\n",                          /* no lower */
        "[lower]\na b\n",                                       /* no bksp/enter */
        "[lower]\n{shift} a {bksp} {enter}\n",                  /* shift without upper */
        "[lower]\n{extra} a {bksp} {enter}\n[extra]\nb {abc}\n", /* extra without label */
        "extra=x\n[lower]\n{extra} a {bksp} {enter}\n[extra]\nb\n", /* extra without abc */
        "[lower]\na {bksp} {enter}\n[lower]\nb\n",              /* layer twice */
        "[lower]\na {bksp} {enter}\n[numbers]\n1\n",            /* unknown layer */
        "a b\n[lower]\na {bksp} {enter}\n",                     /* keys outside a layer */
        "[lower]\na b c d e f g h i j k l m n o {bksp} {enter}\n", /* too many keys */
        "[lower]\nabcdefghijkl {bksp} {enter}\n",               /* key too long */
        "[lower]\na\tb {bksp} {enter}\n",                       /* control character */
        "[lower]\na {bksp} {enter}\n1\n2\n3\n4\n5\n",           /* too many rows */
        "[lower]\n\xC3 {bksp} {enter}\n",                       /* bad UTF-8 */
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK_EQ(parse(bad[i], &l), MC_ERR_INVALID_ARG);
    }
    CHECK(mc_kbd_code_valid("fr-azerty") && mc_kbd_code_valid("pl"));
    CHECK(!mc_kbd_code_valid("FR") && !mc_kbd_code_valid("-fr") && !mc_kbd_code_valid("a_b") &&
          !mc_kbd_code_valid("x"));
}

void test_kbd(void)
{
    CHECK_EQ(mc_kbd_init(), MC_OK);
    CHECK_EQ(mc_kbd_add_listener(on_change, NULL), MC_OK);
    char code[MC_KBD_CODE_MAX];
    mc_kbd_current(code);
    CHECK_STR(code, "de-qwertz");
    CHECK_EQ(mc_kbd_count(), 2);
    CHECK_EQ(mc_kbd_active_count(), 1);
    const mc_kbd_layout_t *de = mc_kbd_layout();
    CHECK_STR(de->layer[MC_KBD_LOWER].row[0].keys[10].text, "ü");

    /* the last active layout stays */
    CHECK_EQ(mc_kbd_set_active("de-qwertz", false), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_kbd_set_active("xx-none", true), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_kbd_set_active("en-qwerty", true), MC_OK);
    CHECK_EQ(s_calls, 1);
    CHECK_EQ(mc_kbd_active_count(), 2);
    CHECK_EQ(mc_kbd_next(), MC_OK);
    mc_kbd_current(code);
    CHECK_STR(code, "en-qwerty");
    CHECK_STR(mc_kbd_layout()->layer[MC_KBD_LOWER].row[0].keys[5].text, "y");
    CHECK_EQ(mc_kbd_next(), MC_OK);
    mc_kbd_current(code);
    CHECK_STR(code, "de-qwertz");

    /* a pack: listed, parsed on first use, active through select */
    mc_kbd_source_t src = {.size = src_size, .read = src_read, .stamp = 1};
    CHECK_EQ(mc_kbd_pack_add("de-qwertz", "x", &src), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_kbd_pack_add("pl", "Polski", &src), MC_OK);
    CHECK_EQ(mc_kbd_count(), 3);
    mc_kbd_info_t info;
    CHECK_EQ(mc_kbd_info(2, &info), MC_OK);
    CHECK_STR(info.code, "pl");
    CHECK(!info.active && !info.builtin);
    CHECK_EQ(s_reads, 0);
    CHECK_EQ(mc_kbd_select("pl"), MC_OK);
    const mc_kbd_layout_t *pl = mc_kbd_layout();
    CHECK_EQ(s_reads, 1);
    CHECK_STR(pl->extra_label, "ąę");
    CHECK(mc_kbd_layout() == pl); /* parsed once */
    CHECK_EQ(mc_kbd_info(2, &info), MC_OK);
    CHECK(info.active && info.current);
    char stored[64] = "";
    size_t len = sizeof(stored) - 1;
    CHECK_EQ(mc_settings_get("os.keyboard", "current", stored, &len), MC_OK);
    CHECK_STR(stored, "pl");

    /* the pack goes: back to an available one, the choice stays stored */
    int calls = s_calls;
    CHECK_EQ(mc_kbd_pack_remove("pl"), MC_OK);
    mc_kbd_restore();
    CHECK_EQ(s_calls, calls + 1);
    mc_kbd_current(code);
    CHECK_STR(code, "de-qwertz");
    CHECK_STR(pl->extra_label, "ąę"); /* still valid */
    CHECK_EQ(mc_kbd_pack_add("pl", "Polski", &src), MC_OK);
    mc_kbd_current(code);
    CHECK_STR(code, "pl");

    /* back to the default for the other tests */
    CHECK_EQ(mc_kbd_select("de-qwertz"), MC_OK);
    CHECK_EQ(mc_kbd_set_active("pl", false), MC_OK);
    CHECK_EQ(mc_kbd_set_active("en-qwerty", false), MC_OK);
    CHECK_EQ(mc_kbd_pack_remove("pl"), MC_OK);
    CHECK_EQ(mc_kbd_active_count(), 1);
}
