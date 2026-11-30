#include <stdint.h>

#include "mc_settings.h"
#include "../../components/mc_settings/src/mc_settings_port.h"
#include "mc_test.h"

void test_settings(void)
{
    uint32_t v = 0;
    size_t len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.a", "k", &v, &len), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_settings_init(), MC_OK);

    /* Existing untagged OS data must remain protected even when the attacker
     * accesses and erases its own namespace before the OS uses the value. */
    const char *attacker = "org.test0.42e1741a";
    CHECK_EQ(mc_hash_fnv1a("os.mesh"), mc_hash_fnv1a(attacker));
    char old_ns[MC_SETTINGS_NS_LEN];
    snprintf(old_ns, sizeof(old_ns), "m%08x", (unsigned)mc_hash_fnv1a("os.mesh"));
    uint32_t identity = 0x12345678, evil = 0x87654321;
    CHECK_EQ(mc_settings_port_set(old_ns, "identity", &identity, sizeof(identity)), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get(attacker, "identity", &v, &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_settings_set(attacker, "identity", &evil, sizeof(evil)), MC_OK);
    CHECK_EQ(mc_settings_erase_owner(attacker), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("os.mesh", "identity", &v, &len), MC_OK);
    CHECK_EQ(v, identity);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get(attacker, "identity", &v, &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_settings_erase_owner("os.mesh"), MC_OK);

    /* Third-party legacy owners are unidentifiable: never adopt, expose or
     * delete a 32-bit namespace on the strength of a guessed owner ID. */
    snprintf(old_ns, sizeof(old_ns), "m%08x", (unsigned)mc_hash_fnv1a("test.thirdparty"));
    CHECK_EQ(mc_settings_port_set(old_ns, "k", &identity, sizeof(identity)), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.thirdparty", "k", &v, &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_settings_erase_owner("test.thirdparty"), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_port_get(old_ns, "k", &v, &len), MC_OK);
    CHECK_EQ(v, identity);
    CHECK_EQ(mc_settings_port_erase_all(old_ns), MC_OK);

    /* A collision in the new shortened hash fails closed against the stored
     * full owner for read, write and whole-namespace deletion. */
    char guarded[MC_SETTINGS_NS_LEN];
    mc_settings_namespace("test.guarded", guarded);
    const char different[] = "test.other";
    CHECK_EQ(mc_settings_port_set(guarded, "_mc_owner", different, sizeof(different)), MC_OK);
    len = sizeof(v);
    CHECK_EQ(mc_settings_get("test.guarded", "k", &v, &len), MC_ERR_DENIED);
    CHECK_EQ(mc_settings_set("test.guarded", "k", &identity, sizeof(identity)), MC_ERR_DENIED);
    CHECK_EQ(mc_settings_erase_owner("test.guarded"), MC_ERR_DENIED);
    CHECK_EQ(mc_settings_port_erase_all(guarded), MC_OK);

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
    CHECK_EQ(mc_settings_set("test.a", "_mc_owner", &w, sizeof(w)), MC_ERR_INVALID_ARG);

    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace("de.example.weather", ns);
    CHECK_EQ(strlen(ns), 15);
    CHECK_EQ(ns[0], 'n');
}
