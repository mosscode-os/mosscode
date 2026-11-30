/* WebAssembly host: sandbox checks with small test modules (test/wasm). */
#include <stdlib.h>
#include "mc_gate_os.h"
#include "mc_test.h"
#include "mc_wasm.h"
#include "mc_crash.h"
#include "mc_notify.h"
#include "mc_shell.h"
#include "mc_tasks.h"
#include "mc_settings.h"

#define DECL(n)                         \
    extern const uint8_t test_wasm_##n[]; \
    extern const size_t test_wasm_##n##_size;
DECL(sandbox)
DECL(trap)
DECL(bad_str)
DECL(big)
DECL(ignore_quit)
DECL(imports)
DECL(spin)
DECL(kv_collision)

static mc_err_t run(const char *id, const uint8_t *module, size_t size)
{
    mc_app_manifest_t *m = calloc(1, sizeof(*m)); /* must outlive the registration */
    m->id = id;
    m->name = id;
    m->psram_kib = 80;
    mc_wasm_app_t wa = {.manifest = m, .module = module, .module_size = size};
    CHECK_EQ(mc_wasm_register(&wa), MC_OK);
    mc_app_t *app = NULL;
    CHECK_EQ(mc_gate_app_open(m, &app), MC_OK);
    mc_err_t err = mc_wasm_app_main(app);
    mc_gate_app_close(app);
    return err;
}

/* Code that WAMR would run while instantiating, before the instance can be
 * stopped: one function () -> () whose body traps (unreachable). Run, it
 * would fail with another error than MC_ERR_NOT_SUPPORTED. */
#define WASM_HEAD 0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, \
                  0x01, 0x04, 0x01, 0x60, 0x00, 0x00, /* type () -> () */ \
                  0x03, 0x02, 0x01, 0x00              /* func 0 */
#define WASM_TRAP_BODY 0x0a, 0x05, 0x01, 0x03, 0x00, 0x00, 0x0b
static const uint8_t s_start_fn[] = {WASM_HEAD, 0x08, 0x01, 0x00 /* start = func 0 */, WASM_TRAP_BODY};
static const uint8_t s_ctors[] = {WASM_HEAD,
                                  0x07, 0x15, 0x01, 0x11, '_', '_', 'w', 'a', 's', 'm', '_', 'c', 'a', 'l', 'l',
                                  '_', 'c', 't', 'o', 'r', 's', 0x00, 0x00, /* export func 0 */
                                  WASM_TRAP_BODY};
static const uint8_t s_cut[] = {WASM_HEAD, 0x08, 0x05, 0x00}; /* section longer than the module */

static bool s_load_fail;

static mc_err_t load_sandbox(const char *id, void *buf, size_t size)
{
    (void)id;
    if (s_load_fail || size != test_wasm_sandbox_size) {
        return MC_ERR_DENIED;
    }
    memcpy(buf, test_wasm_sandbox, size);
    return MC_OK;
}

/* Runs after test_gate (the gate is sealed, the settings store is ready). */
void test_wasm(void)
{
    CHECK_EQ(mc_wasm_init(), MC_OK);
    CHECK_EQ(mc_wasm_init(), MC_ERR_INVALID_STATE);

    CHECK_EQ(run("test.wasm.sandbox", test_wasm_sandbox, test_wasm_sandbox_size), MC_OK);
    CHECK_EQ(run("test.wasm.trap", test_wasm_trap, test_wasm_trap_size), MC_ERR_CRASHED);
    CHECK_EQ(run("test.wasm.badstr", test_wasm_bad_str, test_wasm_bad_str_size), MC_ERR_CRASHED);
    CHECK_EQ(run("test.wasm.big", test_wasm_big, test_wasm_big_size), MC_ERR_QUOTA);
    CHECK_EQ(run("test.wasm.imports", test_wasm_imports, test_wasm_imports_size), MC_OK);

    /* A real WASM app with the colliding legacy hash must not reach or
     * overwrite the mesh identity through the capability-free KV imports. */
    uint32_t identity = 0x12345678, result = 0;
    size_t result_size = sizeof(result);
    CHECK_EQ(mc_settings_set("os.mesh", "identity", &identity, sizeof(identity)), MC_OK);
    CHECK_EQ(run("org.test0.42e1741a", test_wasm_kv_collision, test_wasm_kv_collision_size), MC_OK);
    CHECK_EQ(mc_settings_get("os.mesh", "identity", &result, &result_size), MC_OK);
    CHECK_EQ(result, identity);
    CHECK_EQ(mc_settings_erase_owner("org.test0.42e1741a"), MC_OK);
    CHECK_EQ(mc_settings_erase("os.mesh", "identity"), MC_OK);

    static const uint8_t garbage[] = {0x00, 'a', 's', 'm', 0x99, 0x99, 0x99, 0x99, 0x01, 0x02};
    CHECK_EQ(run("test.wasm.garbage", garbage, sizeof(garbage)), MC_ERR_INVALID_ARG);
    CHECK_EQ(run("test.wasm.start", s_start_fn, sizeof(s_start_fn)), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(run("test.wasm.ctors", s_ctors, sizeof(s_ctors)), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(run("test.wasm.cut", s_cut, sizeof(s_cut)), MC_ERR_INVALID_ARG);

    /* unknown app and duplicate registration */
    mc_app_manifest_t m = {.id = "test.wasm.none", .name = "x", .psram_kib = 80};
    mc_app_t *app = NULL;
    CHECK_EQ(mc_gate_app_open(&m, &app), MC_OK);
    CHECK_EQ(mc_wasm_app_main(app), MC_ERR_NOT_FOUND);
    mc_gate_app_close(app);
    mc_app_manifest_t dup = {.id = "test.wasm.sandbox", .name = "x", .psram_kib = 80};
    mc_wasm_app_t wa = {.manifest = &dup, .module = test_wasm_sandbox, .module_size = test_wasm_sandbox_size};
    CHECK_EQ(mc_wasm_register(&wa), MC_ERR_INVALID_STATE);

    /* module loaded on start (from the card), refused when the loader fails */
    static mc_app_manifest_t lm = {.id = "test.wasm.loaded", .name = "x", .psram_kib = 80};
    mc_wasm_app_t lw = {.manifest = &lm, .module_size = test_wasm_sandbox_size, .load = load_sandbox};
    CHECK_EQ(mc_wasm_register(&lw), MC_OK);
    CHECK_EQ(mc_gate_app_open(&lm, &app), MC_OK);
    CHECK_EQ(mc_wasm_app_main(app), MC_OK);
    s_load_fail = true;
    CHECK_EQ(mc_wasm_app_main(app), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_app_mem_used(app, MC_GATE_MEM_PSRAM), 0); /* the buffer was freed */
    mc_gate_app_close(app);
    CHECK_EQ(mc_wasm_unregister("test.wasm.loaded"), MC_OK);
    CHECK_EQ(mc_wasm_unregister("test.wasm.loaded"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_wasm_register(&lw), MC_OK); /* the slot is free again */
    CHECK_EQ(mc_wasm_unregister("test.wasm.loaded"), MC_OK);
}

/* Apps run by the shell: forced stop after the quit timeout, crash booking
 * and safe mode. Runs after test_wasm. */
static mc_app_manifest_t s_hang = {.id = "test.wasm.hang", .name = "Hang", .psram_kib = 80,
                                   .caps = MC_CAP_BACKGROUND};
static mc_app_manifest_t s_spin = {.id = "test.wasm.spin", .name = "Spin", .psram_kib = 80};
static mc_app_manifest_t s_crash = {.id = "test.wasm.crashy", .name = "Crashy", .psram_kib = 80,
                                    .caps = MC_CAP_BACKGROUND};

void test_wasm_lifecycle(void)
{
    mc_shell_set_quit_timeout(150);
    mc_wasm_app_t hang = {.manifest = &s_hang, .module = test_wasm_ignore_quit, .module_size = test_wasm_ignore_quit_size};
    mc_wasm_app_t crash = {.manifest = &s_crash, .module = test_wasm_trap, .module_size = test_wasm_trap_size};
    CHECK_EQ(mc_wasm_register(&hang), MC_OK);
    CHECK_EQ(mc_wasm_register(&crash), MC_OK);
    mc_shell_app_t sh = {.manifest = &s_hang, .main = mc_wasm_app_main, .kill = mc_wasm_terminate};
    mc_shell_app_t sc = {.manifest = &s_crash, .main = mc_wasm_app_main, .kill = mc_wasm_terminate};
    CHECK_EQ(mc_shell_register(&sh), MC_OK);
    CHECK_EQ(mc_shell_register(&sc), MC_OK);

    /* ignores QUIT: stopped by force, counted as a crash */
    CHECK_EQ(mc_shell_launch("test.wasm.hang"), MC_OK);
    CHECK(mc_shell_running("test.wasm.hang"));
    CHECK_EQ(mc_shell_stop("test.wasm.hang"), MC_OK);
    CHECK(mc_tasks_wait_idle(3000));
    CHECK(!mc_shell_running("test.wasm.hang"));
    mc_notification_t n;
    CHECK_EQ(mc_notify_list(&n, 1), 1);
    CHECK_STR(n.app_id, "test.wasm.hang");
    CHECK_STR(n.text, "Reagierte nicht und wurde beendet.");
    CHECK(!mc_crash_safe_mode("test.wasm.hang"));
    CHECK(mc_shell_may_background("test.wasm.hang"));

    /* loops without calling the OS: the interpreter stops it as well */
    mc_wasm_app_t spin = {.manifest = &s_spin, .module = test_wasm_spin, .module_size = test_wasm_spin_size};
    CHECK_EQ(mc_wasm_register(&spin), MC_OK);
    mc_shell_app_t ss = {.manifest = &s_spin, .main = mc_wasm_app_main, .kill = mc_wasm_terminate};
    CHECK_EQ(mc_shell_register(&ss), MC_OK);
    CHECK_EQ(mc_shell_launch("test.wasm.spin"), MC_OK);
    mc_tasks_sleep_ms(50);
    CHECK(mc_shell_running("test.wasm.spin"));
    CHECK_EQ(mc_shell_stop("test.wasm.spin"), MC_OK);
    CHECK(mc_tasks_wait_idle(3000));
    CHECK(!mc_shell_running("test.wasm.spin"));
    CHECK_EQ(mc_notify_list(&n, 1), 1);
    CHECK_STR(n.app_id, "test.wasm.spin");

    /* traps twice: safe mode, no background any more */
    CHECK_EQ(mc_shell_launch("test.wasm.crashy"), MC_OK);
    CHECK(mc_tasks_wait_idle(3000));
    CHECK(!mc_crash_safe_mode("test.wasm.crashy"));
    CHECK(mc_shell_may_background("test.wasm.crashy"));
    CHECK_EQ(mc_shell_launch("test.wasm.crashy"), MC_OK);
    CHECK(mc_tasks_wait_idle(3000));
    CHECK(mc_crash_safe_mode("test.wasm.crashy"));
    CHECK(!mc_shell_may_background("test.wasm.crashy"));
    CHECK_EQ(mc_notify_list(&n, 1), 1);
    CHECK_STR(n.text, "Abgesicherter Modus: läuft nicht mehr im Hintergrund.");

    /* crash found in a core dump after a reboot: booked by task name */
    CHECK_EQ(mc_shell_record_crash_by_task("hang"), MC_OK); /* last part of the id, not the name */
    CHECK(mc_crash_safe_mode("test.wasm.hang")); /* forced stop + core dump = 2 */
    CHECK_EQ(mc_shell_record_crash_by_task("unknown"), MC_ERR_NOT_FOUND);
    mc_shell_set_quit_timeout(MC_SHELL_QUIT_TIMEOUT_MS);
}
