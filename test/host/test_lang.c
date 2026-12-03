/* Languages: placeholders, strings.txt, built-in tables and language packs. */
#include <stdlib.h>
#include "mc_display.h"
#include "mc_fonts.h"
#include "mc_lang.h"
#include "mc_lang_text.h"
#include "mc_settings.h"
#include "mc_test.h"
#include "test_texts.h"

void test_text_fmt(void)
{
    char buf[32];
    CHECK_EQ(mc_text_fmt(buf, sizeof(buf), "{1}, {3} {2}", "Mon", "30", "Nov"), 11);
    CHECK_STR(buf, "Mon, Nov 30");
    mc_text_fmt(buf, sizeof(buf), "{2}{1}{2} {9} {x} {0} %s %d {", "a", "b");
    CHECK_STR(buf, "bab  {x} {0} %s %d {"); /* printf formats stay text */
    mc_text_fmt(buf, sizeof(buf), "{1}", NULL);
    CHECK_STR(buf, "");
    /* cut at a UTF-8 boundary: "ä" is two bytes */
    mc_text_fmt(buf, 5, "ab{1}", "cä");
    CHECK_STR(buf, "abc");
    mc_text_fmt(buf, 6, "ab{1}", "cä");
    CHECK_STR(buf, "abcä");
    CHECK_EQ(mc_text_fmtv(buf, 1, "abc", NULL, 0), 0);
    CHECK_STR(buf, "");
    CHECK_EQ(mc_text_placeholders("{1} {3} {1} {10} {}"), 0x5);

    CHECK(mc_utf8_text_valid("Grüße\nzwei", strlen("Grüße\nzwei")));
    CHECK(!mc_utf8_text_valid("a\tb", 3));
    CHECK(!mc_utf8_text_valid("\xC3", 1));
    CHECK(!mc_utf8_text_valid("\xC0\xAF", 2)); /* overlong */
}

static const char PACK_TXT[] =
    "# Test pack\n"
    "[os.test]\r\n"
    "greeting=Witaj\n"
    "date={1}, {2} {3}\n"
    "multiline=Linia 1\\nLinia 2 \\\\ ok\n"
    "only_de={4} breaks\n"          /* placeholder the German text lacks: ignored */
    "BadKey=x\n"
    "broken=bad \\t escape\n"
    "ctrl=a\x01" "b\n"
    "files.one={1} plik\n"
    "files.few={1} pliki\n"
    "files.many={1} plików {2}\n"  /* a placeholder KEY.other lacks: ignored */
    "[bad section]\n"
    "greeting=never\n"
    "[org.example.app]\n"
    "title=Tytuł\n";

static const char *s_pack_txt = PACK_TXT;
static int s_reads, s_fail;

static mc_err_t src_size(void *ctx, const char *code, const char *file, uint32_t *size)
{
    (void)ctx;
    (void)code;
    if (s_fail) {
        return MC_ERR_IO;
    }
    if (strcmp(file, "strings.txt") == 0) {
        *size = (uint32_t)strlen(s_pack_txt);
        return MC_OK;
    }
    if (strcmp(file, "font-20.bin") == 0) {
        *size = 4;
        return MC_OK;
    }
    return MC_ERR_NOT_FOUND;
}

static mc_err_t src_read(void *ctx, const char *code, const char *file, void *buf, size_t size)
{
    (void)ctx;
    (void)code;
    s_reads++;
    if (strcmp(file, "strings.txt") == 0) {
        memcpy(buf, s_pack_txt, size);
    } else {
        memcpy(buf, "FONT", size);
    }
    return MC_OK;
}

static int s_calls;
static void on_change(void *ctx)
{
    (void)ctx;
    s_calls++;
}

void test_plural(void)
{
    static const struct {
        const char *code;
        uint32_t n;
        mc_plural_t want;
    } CASES[] = {
        {"de", 0, MC_PLURAL_OTHER}, {"de", 1, MC_PLURAL_ONE}, {"en", 2, MC_PLURAL_OTHER},
        {"fr", 0, MC_PLURAL_ONE},   {"fr", 1, MC_PLURAL_ONE}, {"fr", 2, MC_PLURAL_OTHER},
        {"pt-br", 0, MC_PLURAL_ONE}, {"pt-pt", 0, MC_PLURAL_OTHER},
        {"pl", 1, MC_PLURAL_ONE},   {"pl", 2, MC_PLURAL_FEW}, {"pl", 4, MC_PLURAL_FEW},
        {"pl", 5, MC_PLURAL_MANY},  {"pl", 12, MC_PLURAL_MANY}, {"pl", 22, MC_PLURAL_FEW},
        {"pl", 21, MC_PLURAL_MANY}, {"pl", 0, MC_PLURAL_MANY}, {"pl", 112, MC_PLURAL_MANY},
        {"uk", 21, MC_PLURAL_ONE},  {"ru", 11, MC_PLURAL_MANY}, {"ru", 3, MC_PLURAL_FEW},
        {"cs", 3, MC_PLURAL_FEW},   {"cs", 5, MC_PLURAL_OTHER}, {"hr", 21, MC_PLURAL_ONE},
        {"sl", 102, MC_PLURAL_TWO}, {"lt", 11, MC_PLURAL_OTHER}, {"lt", 22, MC_PLURAL_FEW},
        {"lv", 10, MC_PLURAL_ZERO}, {"ro", 0, MC_PLURAL_FEW},   {"ro", 20, MC_PLURAL_OTHER},
        {"ar", 0, MC_PLURAL_ZERO},  {"ar", 2, MC_PLURAL_TWO},   {"ar", 105, MC_PLURAL_FEW},
        {"ar", 111, MC_PLURAL_MANY}, {"ar", 100, MC_PLURAL_OTHER}, {"ga", 7, MC_PLURAL_MANY},
        {"ja", 1, MC_PLURAL_OTHER}, {"cy", 6, MC_PLURAL_MANY},  {NULL, 1, MC_PLURAL_ONE},
    };
    for (size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
        if (mc_lang_plural_of(CASES[i].code, CASES[i].n) != CASES[i].want) {
            CHECK_STR(CASES[i].code ? CASES[i].code : "(null)", "wrong plural form");
        }
    }
    CHECK_STR(mc_lang_plural_name(MC_PLURAL_FEW), "few");
    CHECK_STR(mc_lang_plural_name((mc_plural_t)99), "other");
}

void test_lang(void)
{
    /* reader for strings.txt */
    char out[32];
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "os.test", "greeting", out, sizeof(out)), MC_OK);
    CHECK_STR(out, "Witaj");
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "os.test", "multiline", out, sizeof(out)), MC_OK);
    CHECK_STR(out, "Linia 1\nLinia 2 \\ ok");
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "org.example.app", "title", out, 6), MC_OK);
    CHECK_STR(out, "Tytu"); /* "ł" would not fit whole */
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "os.test", "broken", out, sizeof(out)), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "os.test", "ctrl", out, sizeof(out)), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "os.test", "BadKey", out, sizeof(out)), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_lang_text_find(PACK_TXT, strlen(PACK_TXT), "bad section", "greeting", out, sizeof(out)),
             MC_ERR_NOT_FOUND);

    /* built in: German by default, English on request, stored */
    CHECK(mc_lang_code_valid("de") && mc_lang_code_valid("pt-br") && mc_lang_code_valid("fil"));
    CHECK(!mc_lang_code_valid("d") && !mc_lang_code_valid("DE") && !mc_lang_code_valid("de-") &&
          !mc_lang_code_valid("deutsch") && !mc_lang_code_valid("de_DE") && !mc_lang_code_valid(NULL));
    CHECK_EQ(mc_lang_init(), MC_OK);
    CHECK_EQ(mc_lang_add_listener(on_change, NULL), MC_OK);
    char code[MC_LANG_CODE_MAX];
    mc_lang_code(code);
    CHECK_STR(code, "de");
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Hallo");
    CHECK_STR(mc_lang_text(&test_texts, T_ONLY_DE), "Nur deutsch??");
    CHECK_STR(mc_lang_text(&test_texts, T_COUNT_), "");
    CHECK_STR(mc_lang_text_n(&test_texts, T_FILES_ONE, T_FILES_OTHER, 1), "{1} Datei");
    CHECK_STR(mc_lang_text_n(&test_texts, T_FILES_ONE, T_FILES_OTHER, 0), "{1} Dateien");
    CHECK_STR(mc_lang_text_n(&test_texts, T_FILES_ONE, T_FILES_OTHER, 2), "{1} Dateien");
    CHECK_EQ(mc_lang_set("en"), MC_OK);
    CHECK_EQ(s_calls, 1);
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Hello");
    CHECK_EQ(mc_lang_set("en"), MC_OK);
    CHECK_EQ(s_calls, 1); /* no change, no call */
    CHECK_EQ(mc_lang_set("pl"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_lang_set("EN"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_lang_count(), 2);

    /* a pack: its texts, English for the rest, unsafe placeholders ignored */
    mc_lang_source_t src = {.size = src_size, .read = src_read};
    CHECK_EQ(mc_lang_pack_add("de", "Deutsch", &src), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_lang_pack_add("pl", "Pol\nski", &src), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_lang_pack_add("pl", "Polski", &src), MC_OK);
    CHECK_EQ(mc_lang_count(), 3);
    mc_lang_info_t info;
    CHECK_EQ(mc_lang_info(2, &info), MC_OK);
    CHECK_STR(info.code, "pl");
    CHECK_STR(info.name, "Polski");
    CHECK(!info.builtin);
    CHECK_EQ(mc_lang_info(3, &info), MC_ERR_NOT_FOUND);
    CHECK_EQ(s_reads, 0); /* texts load on activation */
    s_fail = 1;
    CHECK_EQ(mc_lang_set("pl"), MC_ERR_IO);
    s_fail = 0;
    mc_lang_code(code);
    CHECK_STR(code, "en");
    CHECK_EQ(mc_lang_set("pl"), MC_OK);
    CHECK_EQ(s_calls, 2);
    const char *greeting = mc_lang_text(&test_texts, T_GREETING);
    CHECK_STR(greeting, "Witaj");
    CHECK_STR(mc_lang_text(&test_texts, T_DATE), "{1}, {2} {3}");
    CHECK_STR(mc_lang_text(&test_texts, T_MULTILINE), "Linia 1\nLinia 2 \\ ok");
    CHECK_STR(mc_lang_text(&test_texts, T_ONLY_DE), "German only");
    CHECK_STR(mc_lang_text(&test_texts, T_QUOTE), "\"Moss\" \\ 50 %");
    CHECK_STR(mc_lang_pack_text("org.example.app", "title"), "Tytuł");
    /* plural forms: few from the pack, many is unsafe and falls back to other (English) */
    CHECK_EQ(mc_lang_plural(1), MC_PLURAL_ONE);
    CHECK_EQ(mc_lang_plural(22), MC_PLURAL_FEW);
    CHECK_STR(mc_lang_text_n(&test_texts, T_FILES_ONE, T_FILES_OTHER, 1), "{1} plik");
    CHECK_STR(mc_lang_text_n(&test_texts, T_FILES_ONE, T_FILES_OTHER, 3), "{1} pliki");
    CHECK_STR(mc_lang_text_n(&test_texts, T_FILES_ONE, T_FILES_OTHER, 5), "{1} files");
    CHECK(mc_lang_pack_text("org.example.app", "none") == NULL);
    void *font = NULL;
    size_t font_len = 0;
    CHECK_EQ(mc_lang_file_load("font-20.bin", 16, &font, &font_len), MC_OK);
    CHECK(font_len == 4 && memcmp(font, "FONT", 4) == 0);
    mc_lang_file_free(font);
    CHECK_EQ(mc_lang_file_load("font-20.bin", 3, &font, &font_len), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_lang_file_load("font-99.bin", 16, &font, &font_len), MC_ERR_NOT_FOUND);

    /* an update replaces the texts; old pointers stay valid */
    int reads = s_reads;
    CHECK_EQ(mc_lang_pack_add("pl", "Polski", &src), MC_OK); /* same stamp: kept */
    CHECK_EQ(mc_lang_restore(), MC_OK);
    CHECK_EQ(s_reads, reads);
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Witaj");
    static const char NEWER[] = "[os.test]\ngreeting=Cześć\n";
    s_pack_txt = NEWER;
    src.stamp = 2;
    CHECK_EQ(mc_lang_pack_add("pl", "Polski", &src), MC_OK);
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Hello"); /* not loaded yet */
    CHECK_EQ(mc_lang_restore(), MC_OK);
    CHECK_EQ(s_calls, 3);
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Cześć");
    CHECK_STR(greeting, "Witaj");

    /* the pack goes away: English, the choice stays stored */
    CHECK_EQ(mc_lang_pack_remove("pl"), MC_OK);
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Hello");
    CHECK_EQ(mc_lang_restore(), MC_OK);
    CHECK_EQ(s_calls, 4);
    CHECK_EQ(mc_lang_pack_remove("pl"), MC_ERR_NOT_FOUND);
    char stored[MC_LANG_CODE_MAX] = "";
    size_t len = sizeof(stored) - 1;
    CHECK_EQ(mc_settings_get("os.lang", "code", stored, &len), MC_OK);
    CHECK_STR(stored, "pl");
    CHECK_EQ(mc_lang_pack_add("pl", "Polski", &src), MC_OK);
    CHECK_EQ(mc_lang_restore(), MC_OK); /* back with the pack */
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Cześć");
    CHECK_EQ(mc_lang_pack_remove("pl"), MC_OK);

    /* back to the default for the other tests */
    CHECK_EQ(mc_lang_set("de"), MC_OK);
    CHECK_STR(mc_lang_text(&test_texts, T_GREETING), "Hallo");
    s_pack_txt = PACK_TXT;
}

/* A language pack's font extends a built-in one (runs after test_display_lvgl). */
void test_lang_font(void)
{
    static uint8_t font[8192];
    FILE *f = fopen(MC_TEST_LANG_DIR "/font-20-pl.bin", "rb");
    CHECK(f != NULL);
    size_t n = f ? fread(font, 1, sizeof(font), f) : 0;
    if (f) {
        fclose(f);
    }
    CHECK(n > 0 && n < sizeof(font));
    lv_font_glyph_dsc_t g;
    mc_display_ui_lock();
    CHECK(!lv_font_get_glyph_dsc(&mc_font_20, &g, 0x142, 0)); /* "ł" */
    mc_display_ui_unlock();
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRC_LANG, MC_FONT_TEXT_20, font, n), MC_OK);
    memset(font, 0, sizeof(font)); /* copied */
    mc_display_ui_lock();
    CHECK(lv_font_get_glyph_dsc(&mc_font_20, &g, 0x142, 0));
    CHECK(g.resolved_font != &mc_font_20);
    CHECK(lv_font_get_glyph_dsc(&mc_font_20, &g, 'a', 0));
    CHECK(g.resolved_font == &mc_font_20); /* built-in glyphs first */
    CHECK(!lv_font_get_glyph_dsc(&mc_font_28, &g, 0x142, 0)); /* other sizes untouched */
    mc_display_ui_unlock();
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRC_LANG, MC_FONT_TEXT_20, "junk", 4), MC_ERR_INVALID_ARG);
    mc_display_ui_lock();
    CHECK(lv_font_get_glyph_dsc(&mc_font_20, &g, 0x142, 0)); /* the last one stays */
    mc_display_ui_unlock();
    /* a keyboard pack's font comes after the language pack's */
    FILE *f2 = fopen(MC_TEST_LANG_DIR "/font-20-pl.bin", "rb");
    n = f2 ? fread(font, 1, sizeof(font), f2) : 0;
    if (f2) {
        fclose(f2);
    }
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRC_KEYBOARD, MC_FONT_TEXT_20, font, n), MC_OK);
    mc_display_ui_lock();
    const lv_font_t *lang = mc_font_20.fallback;
    CHECK(lang && lang->fallback && !lang->fallback->fallback);
    mc_display_ui_unlock();
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRC_LANG, MC_FONT_TEXT_20, NULL, 0), MC_OK);
    mc_display_ui_lock();
    CHECK(mc_font_20.fallback && !mc_font_20.fallback->fallback); /* the keyboard's alone */
    CHECK(lv_font_get_glyph_dsc(&mc_font_20, &g, 0x142, 0));
    mc_display_ui_unlock();
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRC_KEYBOARD, MC_FONT_TEXT_20, NULL, 0), MC_OK);
    mc_display_ui_lock();
    CHECK(!lv_font_get_glyph_dsc(&mc_font_20, &g, 0x142, 0));
    CHECK(mc_font_20.fallback == NULL);
    mc_display_ui_unlock();
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRC_LANG, MC_FONT_SLOTS, NULL, 0), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_display_font_extend(MC_FONT_SRCS, MC_FONT_TEXT_20, NULL, 0), MC_ERR_INVALID_ARG);
    CHECK_STR(mc_display_font_file(MC_FONT_MONO_48), "font-mono-48.bin");
}
