/* WebAssembly host: sandbox checks with small test modules (test/wasm). */
#include <stdlib.h>
#include "mc_gate_os.h"
#include "mc_test.h"
#include "mc_wasm.h"

#define DECL(n)                         \
    extern const uint8_t test_wasm_##n[]; \
    extern const size_t test_wasm_##n##_size;
DECL(sandbox)
DECL(trap)
DECL(bad_str)
DECL(big)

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

/* Runs after test_gate (the gate is sealed, the settings store is ready). */
void test_wasm(void)
{
    CHECK_EQ(mc_wasm_init(), MC_OK);
    CHECK_EQ(mc_wasm_init(), MC_ERR_INVALID_STATE);

    CHECK_EQ(run("test.wasm.sandbox", test_wasm_sandbox, test_wasm_sandbox_size), MC_OK);
    CHECK_EQ(run("test.wasm.trap", test_wasm_trap, test_wasm_trap_size), MC_ERR_IO);
    CHECK_EQ(run("test.wasm.badstr", test_wasm_bad_str, test_wasm_bad_str_size), MC_ERR_IO);
    CHECK_EQ(run("test.wasm.big", test_wasm_big, test_wasm_big_size), MC_ERR_QUOTA);

    static const uint8_t garbage[] = {0x00, 'a', 's', 'm', 0x99, 0x99, 0x99, 0x99, 0x01, 0x02};
    CHECK_EQ(run("test.wasm.garbage", garbage, sizeof(garbage)), MC_ERR_INVALID_ARG);

    /* unknown app and duplicate registration */
    mc_app_manifest_t m = {.id = "test.wasm.none", .name = "x", .psram_kib = 80};
    mc_app_t *app = NULL;
    CHECK_EQ(mc_gate_app_open(&m, &app), MC_OK);
    CHECK_EQ(mc_wasm_app_main(app), MC_ERR_NOT_FOUND);
    mc_gate_app_close(app);
    mc_app_manifest_t dup = {.id = "test.wasm.sandbox", .name = "x", .psram_kib = 80};
    mc_wasm_app_t wa = {.manifest = &dup, .module = test_wasm_sandbox, .module_size = test_wasm_sandbox_size};
    CHECK_EQ(mc_wasm_register(&wa), MC_ERR_INVALID_STATE);
}
