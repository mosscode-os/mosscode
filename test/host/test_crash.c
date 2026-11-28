#include "mc_crash.h"
#include "mc_test.h"

/* Runs after test_settings. Every mc_crash_boot() is a new boot. */
void test_crash(void)
{
    CHECK_EQ(mc_crash_boot(), MC_OK);
    uint32_t first = mc_crash_boot_number();
    CHECK(first >= 1);
    CHECK_EQ(mc_crash_record("Bad Id"), MC_ERR_INVALID_ARG);

    /* boot 1: one crash, no safe mode */
    CHECK_EQ(mc_crash_record("test.crash"), MC_OK);
    CHECK(!mc_crash_safe_mode("test.crash"));

    /* boot 2: second crash within 3 boots -> safe mode */
    CHECK_EQ(mc_crash_boot(), MC_OK);
    CHECK_EQ(mc_crash_boot_number(), first + 1);
    CHECK_EQ(mc_crash_record("test.crash"), MC_OK);
    CHECK(mc_crash_safe_mode("test.crash"));
    CHECK(!mc_crash_safe_mode("test.other"));

    /* boot 3: still within 3 boots of the older crash */
    CHECK_EQ(mc_crash_boot(), MC_OK);
    CHECK(mc_crash_safe_mode("test.crash"));

    /* boot 4: the older crash is 3 boots back -> no safe mode */
    CHECK_EQ(mc_crash_boot(), MC_OK);
    CHECK(!mc_crash_safe_mode("test.crash"));

    /* two crashes in the same boot count too; clear forgets them */
    CHECK_EQ(mc_crash_record("test.crash2"), MC_OK);
    CHECK_EQ(mc_crash_record("test.crash2"), MC_OK);
    CHECK(mc_crash_safe_mode("test.crash2"));
    CHECK_EQ(mc_crash_clear("test.crash2"), MC_OK);
    CHECK(!mc_crash_safe_mode("test.crash2"));
    CHECK_EQ(mc_crash_clear("test.crash2"), MC_OK);
}
