#include <stdio.h>

#include "app_hello.h"

const mc_app_manifest_t app_hello_manifest = {
    .id = "os.mosscode.hello",
    .name = "Hallo",
    .version = "0.1.0",
    .caps = MC_CAP_NOTIFY,
    .psram_kib = 4,
    .internal_kib = 0,
    .stack_kib = 4,
};

mc_err_t app_hello_main(mc_app_t *app)
{
    uint32_t starts = 0;
    size_t len = sizeof(starts);
    mc_err_t err = mc_gate_kv_get(app, "starts", &starts, &len);
    if (err == MC_ERR_NOT_FOUND) {
        starts = 0;
    } else if (err != MC_OK || len != sizeof(starts)) {
        return err != MC_OK ? err : MC_ERR_IO;
    }
    starts++;
    err = mc_gate_kv_set(app, "starts", &starts, sizeof(starts));
    if (err != MC_OK) {
        return err;
    }

    enum { MSG_LEN = 64 };
    char *msg = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, MSG_LEN);
    if (!msg) {
        return MC_ERR_NO_MEM;
    }
    snprintf(msg, MSG_LEN, "Hallo von Mosscode, Start Nr. %u", (unsigned)starts);
    err = mc_gate_notify_post(app, msg);
    mc_gate_mem_free(app, msg);
    return err;
}
