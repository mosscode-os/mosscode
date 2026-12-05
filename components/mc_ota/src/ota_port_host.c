/* OTA on the host: the image goes to a file if one is set (tests,
 * simulator), else it is only checked; a restart is not possible. */
#include <stdio.h>
#include <string.h>

#include "mc_log.h"
#include "mc_ota.h"

static char s_target[512];
static FILE *s_file;
static bool s_confirmed;

void mc_ota_host_set_target(const char *path)
{
    snprintf(s_target, sizeof(s_target), "%s", path ? path : "");
}

bool mc_ota_host_confirmed(void)
{
    return s_confirmed;
}

mc_err_t mc_ota_port_begin(uint32_t size)
{
    if (size > MC_OTA_IMAGE_MAX) {
        return MC_ERR_FULL;
    }
    s_file = s_target[0] ? fopen(s_target, "wb") : NULL;
    return s_target[0] && !s_file ? MC_ERR_IO : MC_OK;
}

mc_err_t mc_ota_port_write(const void *data, size_t len)
{
    return !s_file || fwrite(data, 1, len, s_file) == len ? MC_OK : MC_ERR_IO;
}

mc_err_t mc_ota_port_end(bool commit)
{
    if (s_file) {
        fclose(s_file);
        s_file = NULL;
        if (!commit) {
            remove(s_target);
        }
    }
    return MC_OK;
}

mc_err_t mc_ota_port_restart(void)
{
    MC_LOGW("mc_ota", "the simulator cannot restart into another OS");
    return MC_ERR_NOT_SUPPORTED;
}

void mc_ota_port_confirm(void)
{
    s_confirmed = true;
}
