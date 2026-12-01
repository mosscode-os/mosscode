#include <stdlib.h>

#include "mc_crypto.h"
#include "mc_json.h"
#include "mc_spore.h"
#include "mc_test.h"

typedef struct {
    const uint8_t *data;
    size_t size;
} mem_t;

static mc_err_t mem_read(void *ctx, uint32_t off, void *buf, size_t len)
{
    mem_t *m = ctx;
    if (off > m->size || len > m->size - off) {
        return MC_ERR_IO;
    }
    memcpy(buf, m->data + off, len);
    return MC_OK;
}

static void test_crypto(void)
{
    uint8_t h[MC_SHA256_LEN];
    char hex[2 * MC_SHA256_LEN + 1];
    mc_sha256("abc", 3, h);
    mc_hex_encode(h, sizeof(h), hex);
    CHECK_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    mc_sha256("", 0, h);
    mc_hex_encode(h, sizeof(h), hex);
    CHECK_STR(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    /* split updates over block borders */
    const char *msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    mc_sha256_t c;
    mc_sha256_init(&c);
    for (const char *p = msg; *p; p++) {
        mc_sha256_update(&c, p, 1);
    }
    mc_sha256_final(&c, h);
    mc_hex_encode(h, sizeof(h), hex);
    CHECK_STR(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    uint8_t back[MC_SHA256_LEN];
    CHECK_EQ(mc_hex_decode(hex, back, sizeof(back)), MC_OK);
    CHECK(memcmp(back, h, sizeof(h)) == 0);
    CHECK_EQ(mc_hex_decode("abc", back, 2), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_hex_decode("zz", back, 1), MC_ERR_INVALID_ARG);

    /* RFC 8032, test 1 (empty message) */
    uint8_t seed[32], sk[64], pk[32], sig[64];
    mc_hex_decode("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed, 32);
    mc_ed25519_keypair(seed, sk, pk);
    mc_hex_encode(pk, 32, hex);
    CHECK_STR(hex, "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
    mc_ed25519_sign(sig, sk, "", 0);
    char sighex[129];
    mc_hex_encode(sig, 64, sighex);
    CHECK_STR(sighex, "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                      "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    CHECK(mc_ed25519_verify(sig, pk, "", 0));
    sig[0] ^= 1;
    CHECK(!mc_ed25519_verify(sig, pk, "", 0));
    sig[0] ^= 1;
    CHECK(!mc_ed25519_verify(sig, pk, "x", 1));
    CHECK(mc_crypto_equal("ab", "ab", 2));
    CHECK(!mc_crypto_equal("ab", "ac", 2));
}

static const char *MANIFEST = "{\"id\":\"de.test.app\",\"name\":\"Test\",\"version\":\"1.2.3\",\"os_min\":\"0.1\","
                              "\"caps\":[\"NOTIFY\"],\"psram_kib\":80,\"icon\":\"list\"}";

static void test_zip(void)
{
    static uint8_t pkg[2048];
    size_t len = 0;
    const uint8_t wasm[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    mc_spore_file_t files[] = {
        {"app.json", MANIFEST, strlen(MANIFEST)},
        {"app.wasm", wasm, sizeof(wasm)},
        {"assets/icon.png", "png", 3},
    };
    CHECK_EQ(mc_spore_build(files, 3, pkg, sizeof(pkg), &len), MC_OK);
    mem_t m = {pkg, len};
    mc_spore_dir_t dir;
    CHECK_EQ(mc_spore_open(mem_read, &m, (uint32_t)len, &dir), MC_OK);
    CHECK_EQ(dir.count, 3);
    const mc_spore_entry_t *e = mc_spore_find(&dir, "app.wasm");
    CHECK(e && e->size == sizeof(wasm));
    uint8_t buf[16];
    CHECK_EQ(mc_spore_read_entry(mem_read, &m, e, buf, sizeof(buf)), MC_OK);
    CHECK(memcmp(buf, wasm, sizeof(wasm)) == 0);
    CHECK_EQ(mc_spore_read_entry(mem_read, &m, e, buf, 4), MC_ERR_BUF_TOO_SMALL);
    CHECK(mc_spore_find(&dir, "assets/icon.png") != NULL);
    CHECK(mc_spore_find(&dir, "none") == NULL);

    /* a flipped byte in the data fails the CRC */
    uint8_t copy[2048];
    memcpy(copy, pkg, len);
    mem_t mc = {copy, len};
    copy[e->offset] ^= 0xFF;
    CHECK_EQ(mc_spore_read_entry(mem_read, &mc, e, buf, sizeof(buf)), MC_ERR_INVALID_ARG);

    /* any truncation, an appended comment or a changed byte in the headers is rejected or harmless */
    for (size_t cut = 0; cut < len; cut++) {
        mem_t t = {pkg, cut};
        CHECK_EQ(mc_spore_open(mem_read, &t, (uint32_t)cut, &dir), MC_ERR_INVALID_ARG);
    }
    for (size_t i = 0; i < len; i++) {
        memcpy(copy, pkg, len);
        copy[i] ^= 0x41;
        mc_spore_open(mem_read, &mc, (uint32_t)len, &dir); /* must not crash */
    }

    /* bad names */
    static const char *const bad_names[] = {"../x", "/abs", "a//b", "a/b/c", ".", "a b", "x\\y"};
    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        mc_spore_file_t f = {bad_names[i], "x", 1};
        CHECK_EQ(mc_spore_build(&f, 1, copy, sizeof(copy), &len), MC_ERR_INVALID_ARG);
    }
    /* duplicate entries */
    mc_spore_file_t dup[] = {{"a", "1", 1}, {"a", "2", 1}};
    CHECK_EQ(mc_spore_build(dup, 2, copy, sizeof(copy), &len), MC_OK);
    mem_t md = {copy, len};
    CHECK_EQ(mc_spore_open(mem_read, &md, (uint32_t)len, &dir), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_spore_build(files, 3, copy, 40, &len), MC_ERR_BUF_TOO_SMALL);
}

static void test_manifest(void)
{
    mc_spore_manifest_t m;
    CHECK_EQ(mc_spore_manifest_parse(MANIFEST, strlen(MANIFEST), NULL, &m), MC_OK);
    CHECK_STR(m.id, "de.test.app");
    CHECK_STR(m.entry, "app.wasm");
    CHECK_STR(m.refresh, "text");
    CHECK_EQ(m.stack_kib, 8);
    CHECK_EQ(m.cap_count, 1);
    CHECK_STR(m.caps[0], "NOTIFY");
    CHECK_STR(m.icon, "list");

    static const char *const bad[] = {
        "{\"id\":\"Bad\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"name\":\"\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0\",\"os_min\":\"0.1\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"01.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"x\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":1}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"entry\":\"../x\"}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"caps\":[\"A\",\"A\"]}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"caps\":\"NET\"}",
        "{\"id\":\"de.a\",\"name\":\"T\\nX\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"refresh\":\"x\"}",
        "[]",
        /* names in other languages */
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"i18n\":[]}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,"
        "\"i18n\":{\"EN\":{\"name\":\"X\"}}}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,"
        "\"i18n\":{\"en\":{\"name\":\"\"}}}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,"
        "\"i18n\":{\"en\":{\"name\":\"X\",\"icon\":\"x\"}}}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,"
        "\"i18n\":{\"en\":{\"name\":\"A name that is far too long for it\"}}}",
        /* language packs */
        "{\"id\":\"de.a\",\"type\":\"font\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64}",
        "{\"id\":\"de.a\",\"type\":\"lang\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\","
        "\"lang_name\":\"Polski\"}",
        "{\"id\":\"de.a\",\"type\":\"lang\",\"lang\":\"de\",\"lang_name\":\"Deutsch\",\"name\":\"T\","
        "\"version\":\"1.0.0\",\"os_min\":\"0.1\"}",
        "{\"id\":\"de.a\",\"type\":\"lang\",\"lang\":\"pl\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\"}",
        "{\"id\":\"de.a\",\"type\":\"lang\",\"lang\":\"pl\",\"lang_name\":\"Polski\",\"name\":\"T\","
        "\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"caps\":[\"SD\"]}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"lang\":\"pl\"}",
        /* keyboard packs */
        "{\"id\":\"de.a\",\"type\":\"keyboard\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.15\","
        "\"layout_name\":\"X\"}",
        "{\"id\":\"de.a\",\"type\":\"keyboard\",\"layout\":\"FR\",\"layout_name\":\"X\",\"name\":\"T\","
        "\"version\":\"1.0.0\",\"os_min\":\"0.15\"}",
        "{\"id\":\"de.a\",\"type\":\"keyboard\",\"layout\":\"fr-azerty\",\"name\":\"T\",\"version\":\"1.0.0\","
        "\"os_min\":\"0.15\"}",
        "{\"id\":\"de.a\",\"type\":\"keyboard\",\"layout\":\"fr-azerty\",\"layout_name\":\"X\",\"name\":\"T\","
        "\"version\":\"1.0.0\",\"os_min\":\"0.15\",\"caps\":[\"SD\"]}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"layout\":\"fr\"}",
        "{\"id\":\"de.a\",\"name\":\"T\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"psram_kib\":64,\"keyboard\":\"fr\"}",
        "{\"id\":\"de.a\",\"type\":\"lang\",\"lang\":\"pl\",\"lang_name\":\"Polski\",\"name\":\"T\","
        "\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"keyboard\":\"PL!\"}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK_EQ(mc_spore_manifest_parse(bad[i], strlen(bad[i]), NULL, &m), MC_ERR_INVALID_ARG);
    }

    /* names in the language of the device */
    static const char I18N[] = "{\"id\":\"de.a\",\"name\":\"Zähler\",\"description\":\"Zählt.\",\"version\":\"1.0.0\","
                               "\"os_min\":\"0.14\",\"psram_kib\":64,\"i18n\":{\"en\":{\"name\":\"Counter\","
                               "\"description\":\"Counts.\"},\"pl\":{\"name\":\"Licznik\"},\"de\":{}}}";
    CHECK_EQ(mc_spore_manifest_parse(I18N, strlen(I18N), NULL, &m), MC_OK);
    CHECK_STR(m.name, "Zähler");
    CHECK_EQ(mc_spore_manifest_parse(I18N, strlen(I18N), "de", &m), MC_OK);
    CHECK_STR(m.name, "Zähler");
    CHECK_EQ(mc_spore_manifest_parse(I18N, strlen(I18N), "en", &m), MC_OK);
    CHECK_STR(m.name, "Counter");
    CHECK_STR(m.description, "Counts.");
    CHECK_EQ(mc_spore_manifest_parse(I18N, strlen(I18N), "pl", &m), MC_OK);
    CHECK_STR(m.name, "Licznik");
    CHECK_STR(m.description, "Zählt."); /* the plain one: pl has a name only */
    CHECK_EQ(mc_spore_manifest_parse(I18N, strlen(I18N), "fr", &m), MC_OK);
    CHECK_STR(m.name, "Counter");
    CHECK_EQ(m.type, MC_SPORE_TYPE_APP);
    static const char LANG[] = "{\"id\":\"org.mosscode.lang.pl\",\"type\":\"lang\",\"lang\":\"pl\","
                               "\"lang_name\":\"Polski\",\"name\":\"Polski\",\"version\":\"1.0.0\",\"os_min\":\"0.14\"}";
    CHECK_EQ(mc_spore_manifest_parse(LANG, strlen(LANG), "de", &m), MC_OK);
    CHECK_EQ(m.type, MC_SPORE_TYPE_LANG);
    CHECK_STR(m.lang, "pl");
    CHECK_STR(m.lang_name, "Polski");
    CHECK_EQ(m.psram_kib, 0);
    CHECK(mc_spore_lang_valid("pt-br") && !mc_spore_lang_valid("PT") && !mc_spore_lang_valid("toolong1"));
    static const char LANG_KBD[] = "{\"id\":\"org.mosscode.lang-pl\",\"type\":\"lang\",\"lang\":\"pl\","
                                   "\"lang_name\":\"Polski\",\"name\":\"Polski\",\"version\":\"1.1.0\",\"os_min\":\"0.14\","
                                   "\"keyboard\":\"pl\"}";
    CHECK_EQ(mc_spore_manifest_parse(LANG_KBD, strlen(LANG_KBD), NULL, &m), MC_OK);
    CHECK_STR(m.layout, "pl"); /* suggested layout */
    static const char KBD[] = "{\"id\":\"org.mosscode.kbd-fr\",\"type\":\"keyboard\",\"layout\":\"fr-azerty\","
                              "\"layout_name\":\"Français (AZERTY)\",\"name\":\"AZERTY\",\"version\":\"1.0.0\","
                              "\"os_min\":\"0.15\"}";
    CHECK_EQ(mc_spore_manifest_parse(KBD, strlen(KBD), NULL, &m), MC_OK);
    CHECK_EQ(m.type, MC_SPORE_TYPE_KEYBOARD);
    CHECK_STR(m.layout, "fr-azerty");
    CHECK_STR(m.layout_name, "Français (AZERTY)");
    CHECK_EQ(m.cap_count, 0);

    CHECK(mc_spore_version_valid("0.10.2"));
    CHECK(!mc_spore_version_valid("1.2.3-beta"));
    CHECK(!mc_spore_version_valid("1..3"));
    CHECK(mc_spore_version_cmp("1.10.0", "1.9.9") > 0);
    CHECK(mc_spore_version_cmp("1.2.3", "1.2.3") == 0);
    CHECK(mc_spore_version_cmp("0.1.0", "0.1.1") < 0);
    CHECK(mc_spore_abi_ok("0.1", 0, 1));
    CHECK(mc_spore_abi_ok("0.1", 0, 2));
    CHECK(!mc_spore_abi_ok("0.3", 0, 2));
    CHECK(!mc_spore_abi_ok("1.0", 0, 9));
    CHECK(mc_spore_abi_ok("0.10", 0, 10)); /* minor versions are numbers: 0.10 is after 0.9 */
    CHECK(!mc_spore_abi_ok("0.10", 0, 9));
    CHECK(mc_spore_abi_ok("0.9", 0, 10));

    const char a[2][MC_SPORE_CAP_MAX] = {"NET", "SD"};
    const char b[2][MC_SPORE_CAP_MAX] = {"SD", "NET"};
    const char c[2][MC_SPORE_CAP_MAX] = {"SD", "NOTIFY"};
    CHECK(mc_spore_same_caps(a, 2, b, 2));
    CHECK(!mc_spore_same_caps(a, 2, c, 2));
    CHECK(!mc_spore_same_caps(a, 2, b, 1));
}

static void test_catalog(void)
{
    char sha[65], sig[129];
    memset(sha, 'a', 64);
    sha[64] = 0;
    memset(sig, 'b', 128);
    sig[128] = 0;
    char json[4096];
    snprintf(json, sizeof(json),
             "{\"catalog\":\"test\",\"timestamp\":1764300000,\"apps\":["
             "{\"id\":\"de.a\",\"name\":\"A\",\"version\":\"1.0.0\",\"os_min\":\"0.1\",\"caps\":[\"NET\"],"
             "\"size_kib\":12,\"url\":\"a.spore\",\"sha256\":\"%s\",\"sig\":\"%s\",\"description\":\"Text\"},"
             "{\"id\":\"de.b\",\"name\":\"B\",\"version\":\"bad\",\"os_min\":\"0.1\",\"size_kib\":1,"
             "\"url\":\"b\",\"sha256\":\"%s\",\"sig\":\"%s\"},"
             "{\"id\":\"de.a\",\"name\":\"A2\",\"version\":\"2.0.0\",\"os_min\":\"0.1\",\"size_kib\":1,"
             "\"url\":\"a2\",\"sha256\":\"%s\",\"sig\":\"%s\"},"
             "{\"id\":\"de.pl\",\"type\":\"lang\",\"lang\":\"pl\",\"name\":\"Polnisch\",\"version\":\"1.0.0\","
             "\"os_min\":\"0.14\",\"size_kib\":1,\"url\":\"pl\",\"sha256\":\"%s\",\"sig\":\"%s\","
             "\"i18n\":{\"en\":{\"name\":\"Polish\"}}},"
             "{\"id\":\"de.kbd\",\"type\":\"keyboard\",\"layout\":\"fr-azerty\",\"name\":\"AZERTY\","
             "\"version\":\"1.0.0\",\"os_min\":\"0.15\",\"size_kib\":1,\"url\":\"k\",\"sha256\":\"%s\",\"sig\":\"%s\"}]}",
             sha, sig, sha, sig, sha, sig, sha, sig, sha, sig);
    mc_spore_catalog_t cat;
    mc_spore_catalog_entry_t entries[4];
    static mc_json_tok_t toks[256];
    CHECK_EQ(mc_spore_catalog_parse(json, strlen(json), NULL, &cat, entries, 4, toks, sizeof(toks)), MC_OK);
    CHECK_STR(cat.name, "test");
    CHECK_EQ(cat.timestamp, 1764300000);
    CHECK_EQ(cat.total, 5);
    CHECK_EQ(cat.count, 3); /* bad version and duplicate id skipped */
    CHECK_EQ(entries[2].type, MC_SPORE_TYPE_KEYBOARD);
    CHECK_STR(entries[2].layout, "fr-azerty");
    CHECK_EQ(entries[1].type, MC_SPORE_TYPE_LANG);
    CHECK_STR(entries[1].lang, "pl");
    CHECK_STR(entries[1].name, "Polnisch");
    CHECK_EQ(mc_spore_catalog_parse(json, strlen(json), "en", &cat, entries, 4, toks, sizeof(toks)), MC_OK);
    CHECK_STR(entries[1].name, "Polish");
    CHECK_STR(entries[0].id, "de.a");
    CHECK_EQ(entries[0].size_kib, 12);
    CHECK_EQ(entries[0].sha256[0], 0xaa);
    CHECK_STR(entries[0].description, "Text");
    CHECK_EQ(mc_spore_catalog_parse(json, strlen(json), NULL, &cat, entries, 4, toks, 10 * sizeof(mc_json_tok_t)),
             MC_ERR_NO_MEM);
    CHECK_EQ(mc_spore_catalog_parse("{\"apps\":[]}", 11, NULL, &cat, entries, 4, toks, sizeof(toks)), MC_ERR_INVALID_ARG);
}

void test_spore(void)
{
    test_crypto();
    test_zip();
    test_manifest();
    test_catalog();
}
