#include "mc_json.h"
#include "mc_test.h"

static mc_err_t parse(const char *s, mc_json_t *doc, mc_json_tok_t *toks, size_t n)
{
    return mc_json_parse(doc, s, strlen(s), toks, n);
}

void test_json(void)
{
    mc_json_tok_t toks[64];
    mc_json_t doc;
    char buf[64];
    int64_t v;

    const char *ok = " {\"id\": \"de.x\", \"n\": -42, \"caps\": [\"A\", \"B\"], \"o\": {\"k\": true}, "
                     "\"s\": \"a\\\"b\\u00e4\\ud83d\\ude00\\n\", \"z\": null, \"f\": 1.5e3} ";
    CHECK_EQ(parse(ok, &doc, toks, 64), MC_OK);
    CHECK_EQ(mc_json_type(&doc, 0), MC_JSON_OBJECT);
    CHECK_EQ(mc_json_get_string(&doc, 0, "id", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "de.x");
    CHECK_EQ(mc_json_get_int(&doc, 0, "n", -100, 100, &v), MC_OK);
    CHECK_EQ(v, -42);
    CHECK_EQ(mc_json_get_int(&doc, 0, "n", 0, 100, &v), MC_ERR_INVALID_ARG); /* range */
    CHECK_EQ(mc_json_get_int(&doc, 0, "f", 0, 10000, &v), MC_ERR_INVALID_ARG); /* not an integer */
    CHECK_EQ(mc_json_get_int(&doc, 0, "id", 0, 1, &v), MC_ERR_INVALID_ARG);   /* wrong type */
    CHECK_EQ(mc_json_get_int(&doc, 0, "none", 0, 1, &v), MC_ERR_NOT_FOUND);
    int caps = mc_json_get(&doc, 0, "caps");
    CHECK_EQ(mc_json_type(&doc, caps), MC_JSON_ARRAY);
    CHECK_EQ(mc_json_string(&doc, mc_json_elem(&doc, caps, 1), buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "B");
    CHECK_EQ(mc_json_elem(&doc, caps, 2), -1);
    int o = mc_json_get(&doc, 0, "o");
    CHECK_EQ(mc_json_type(&doc, mc_json_get(&doc, o, "k")), MC_JSON_TRUE);
    CHECK_EQ(mc_json_get(&doc, 0, "k"), -1); /* not a member of the outer object */
    CHECK_EQ(mc_json_get_string(&doc, 0, "s", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "a\"b\xC3\xA4\xF0\x9F\x98\x80\n");
    CHECK_EQ(mc_json_get_string(&doc, 0, "s", buf, 4), MC_ERR_INVALID_ARG); /* too small */
    CHECK_EQ(mc_json_string(&doc, mc_json_get(&doc, 0, "s"), buf, 4), MC_ERR_BUF_TOO_SMALL);
    CHECK_EQ(mc_json_type(&doc, mc_json_get(&doc, 0, "z")), MC_JSON_NULL);

    /* rejected input */
    static const char *const bad[] = {
        "",
        "{",
        "{\"a\":1,}",
        "[1 2]",
        "{\"a\":1} x",
        "{\"a\":1,\"a\":2}",           /* duplicate key */
        "{\"a\\u0062\":1}",            /* escapes in keys */
        "\"\\u0000\"",                 /* NUL */
        "\"\\ud800\"",                 /* lone surrogate */
        "\"\\udc00\"",
        "\"tab\there\"",               /* control character */
        "\"\xC3\x28\"",                /* invalid UTF-8 */
        "\"\xE0\x80\xAF\"",            /* overlong */
        "\"\xED\xA0\x80\"",            /* encoded surrogate */
        "01",
        "-",
        "1.",
        "+1",
        "tru",
        "[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]",
        "\"\\x\"",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        mc_err_t err = parse(bad[i], &doc, toks, 64);
        if (err != MC_ERR_INVALID_ARG) {
            fprintf(stderr, "accepted: %s\n", bad[i]);
        }
        CHECK_EQ(err, MC_ERR_INVALID_ARG);
    }
    CHECK_EQ(parse("[1,2,3]", &doc, toks, 3), MC_ERR_FULL);
    CHECK_EQ(parse("[1,2,3]", &doc, toks, 4), MC_OK);
    CHECK_EQ(parse("9223372036854775807", &doc, toks, 4), MC_OK);
    CHECK_EQ(mc_json_int(&doc, 0, INT64_MIN, INT64_MAX, &v), MC_OK);
    CHECK_EQ(parse("9223372036854775808", &doc, toks, 4), MC_OK);
    CHECK_EQ(mc_json_int(&doc, 0, INT64_MIN, INT64_MAX, &v), MC_ERR_INVALID_ARG);

    /* every prefix of valid JSON is either rejected or valid, never a crash */
    size_t n = strlen(ok);
    for (size_t i = 0; i < n; i++) {
        mc_json_parse(&doc, ok, i, toks, 64);
    }
}
