#include <stdint.h>

#include "mc_settings.h"
#include "mc_test.h"

void test_settings(void)
{
    uint32_t v = 0;
    size_t len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.a", "k", &v, &len), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_settings_init(), MC_OK);

    CHECK_EQ(mc_settings_get("test.a", "k", &v, &len), MC_ERR_NOT_FOUND);

    uint32_t w = 42;
    CHECK_EQ(mc_settings_set("test.a", "k", &w, sizeof(w)), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.a", "k", &v, &len), MC_OK);
    CHECK_EQ(v, 42);
    CHECK_EQ(len, sizeof(v));

    /* length query and too small buffer */
    len = 0;
    CHECK_EQ(mc_settings_get("test.a", "k", NULL, &len), MC_OK);
    CHECK_EQ(len, sizeof(uint32_t));
    uint8_t small;
    len = sizeof(small);
    CHECK_EQ(mc_settings_get("test.a", "k", &small, &len), MC_ERR_BUF_TOO_SMALL);
    CHECK_EQ(len, sizeof(uint32_t));

    /* owners are isolated */
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.b", "k", &v, &len), MC_ERR_NOT_FOUND);

    /* overwrite and erase */
    w = 7;
    CHECK_EQ(mc_settings_set("test.a", "k", &w, sizeof(w)), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.a", "k", &v, &len), MC_OK);
    CHECK_EQ(v, 7);
    CHECK_EQ(mc_settings_erase("test.a", "k"), MC_OK);
    CHECK_EQ(mc_settings_erase("test.a", "k"), MC_ERR_NOT_FOUND);

    /* erase everything of one owner, others stay */
    CHECK_EQ(mc_settings_set("test.a", "k1", &w, sizeof(w)), MC_OK);
    CHECK_EQ(mc_settings_set("test.a", "k2", &w, sizeof(w)), MC_OK);
    CHECK_EQ(mc_settings_set("test.b", "k1", &w, sizeof(w)), MC_OK);
    CHECK_EQ(mc_settings_erase_owner("test.a"), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.a", "k1", &v, &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_settings_get("test.a", "k2", &v, &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_settings_get("test.b", "k1", &v, &len), MC_OK);
    CHECK_EQ(mc_settings_erase_owner("test.none"), MC_OK);
    CHECK_EQ(mc_settings_erase("test.b", "k1"), MC_OK);

    /* argument checks */
    CHECK_EQ(mc_settings_set("test.a", "sixteen_chars_xx", &w, sizeof(w)), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_settings_set("test.a", "", &w, sizeof(w)), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_settings_set("Bad Owner", "k", &w, sizeof(w)), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_settings_set("test.a", "k", &w, 0), MC_ERR_INVALID_ARG);

    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace("de.example.weather", ns);
    CHECK_EQ(strlen(ns), 9);
    CHECK_EQ(ns[0], 'm');
}
