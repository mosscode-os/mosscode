#include "mc_caps.h"
#include "mc_test.h"

void test_caps(void)
{
    mc_caps_t c = 0;
    CHECK_EQ(mc_cap_from_name("NOTIFY", &c), MC_OK);
    CHECK_EQ(c, MC_CAP_NOTIFY);
    CHECK_EQ(mc_cap_from_name("CANVAS", &c), MC_OK);
    CHECK_EQ(c, MC_CAP_CANVAS);
    CHECK_EQ(mc_cap_from_name("notify", &c), MC_ERR_NOT_FOUND);

    for (unsigned i = 0; i < MC_CAP_COUNT; i++) {
        const char *n = mc_cap_name(1u << i);
        CHECK(n != NULL);
        CHECK_EQ(mc_cap_from_name(n, &c), MC_OK);
        CHECK_EQ(c, 1u << i);
    }
    CHECK(mc_cap_name(MC_CAP_NET | MC_CAP_SD) == NULL);

    const char *ok[] = {"NET", "NOTIFY", "BACKGROUND", "PSRAM=256"};
    uint32_t psram = 0;
    CHECK_EQ(mc_caps_parse(ok, 4, &c, &psram), MC_OK);
    CHECK_EQ(c, MC_CAP_NET | MC_CAP_NOTIFY | MC_CAP_BACKGROUND);
    CHECK_EQ(psram, 256);

    const char *unknown[] = {"NET", "ROOT"};
    CHECK_EQ(mc_caps_parse(unknown, 2, &c, &psram), MC_ERR_NOT_FOUND);
    const char *bad_psram[] = {"PSRAM=12k"};
    CHECK_EQ(mc_caps_parse(bad_psram, 1, &c, &psram), MC_ERR_INVALID_ARG);
    const char *zero_psram[] = {"PSRAM=0"};
    CHECK_EQ(mc_caps_parse(zero_psram, 1, &c, &psram), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_caps_parse(ok, 4, &c, NULL), MC_ERR_INVALID_ARG);

    char buf[64];
    CHECK_EQ(mc_caps_format(MC_CAP_NET | MC_CAP_NOTIFY, buf, sizeof(buf)), strlen("NET,NOTIFY"));
    CHECK_STR(buf, "NET,NOTIFY");
    CHECK_EQ(mc_caps_format(0, buf, sizeof(buf)), 0);
    CHECK_STR(buf, "");

    char small[6];
    CHECK_EQ(mc_caps_format(MC_CAP_NET | MC_CAP_NOTIFY, small, sizeof(small)), strlen("NET,NOTIFY"));
    CHECK_STR(small, "NET,N");
    CHECK_EQ(mc_caps_format(MC_CAP_ALL, NULL, 0) > 0, 1);
}
