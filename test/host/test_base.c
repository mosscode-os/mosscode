#include "mc_base.h"
#include "mc_test.h"

void test_base(void)
{
    CHECK(mc_app_id_valid("de.example.weather"));
    CHECK(mc_app_id_valid("os"));
    CHECK(mc_app_id_valid("a-b_c.d1"));
    CHECK(!mc_app_id_valid(NULL));
    CHECK(!mc_app_id_valid(""));
    CHECK(!mc_app_id_valid("1abc"));
    CHECK(!mc_app_id_valid("De.example"));
    CHECK(!mc_app_id_valid("a..b"));
    CHECK(!mc_app_id_valid("a.b."));
    CHECK(!mc_app_id_valid("a b"));

    char id[MC_APP_ID_MAX + 1];
    memset(id, 'a', sizeof(id) - 1);
    id[MC_APP_ID_MAX - 1] = '\0'; /* 63 characters */
    CHECK(mc_app_id_valid(id));
    id[MC_APP_ID_MAX - 1] = 'a';
    id[MC_APP_ID_MAX] = '\0';     /* 64 characters */
    CHECK(!mc_app_id_valid(id));

    /* FNV-1a reference values */
    CHECK_EQ(mc_hash_fnv1a(""), 2166136261u);
    CHECK_EQ(mc_hash_fnv1a("a"), 0xe40c292cu);

    CHECK_STR(mc_err_name(MC_ERR_DENIED), "MC_ERR_DENIED");
}

#include "mc_sem.h"

void test_sem(void)
{
    mc_sem_t sem;
    mc_sem_init(&sem);
    CHECK(!mc_sem_take(&sem, 0));
    CHECK(!mc_sem_take(&sem, 20));
    mc_sem_give(&sem);
    mc_sem_give(&sem);
    CHECK(mc_sem_take(&sem, 0));
    CHECK(mc_sem_take(&sem, MC_SEM_FOREVER));
    CHECK(!mc_sem_take(&sem, 0));
    mc_sem_give(&sem);
    mc_sem_reset(&sem);
    CHECK(!mc_sem_take(&sem, 0));
    CHECK_STR(mc_err_name(MC_ERR_TIMEOUT), "MC_ERR_TIMEOUT");
}
