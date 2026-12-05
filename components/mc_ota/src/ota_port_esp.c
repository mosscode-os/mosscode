/* OTA on the device: the other app slot (ota_0/ota_1), rollback by the
 * bootloader until the new OS confirms itself. Not yet checked on hardware. */
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_log.h"
#include "mc_ota.h"

static const char *TAG = "mc_ota";
static esp_ota_handle_t s_handle;
static const esp_partition_t *s_part;

mc_err_t mc_ota_port_begin(uint32_t size)
{
    s_part = esp_ota_get_next_update_partition(NULL);
    if (!s_part || size > s_part->size) {
        return MC_ERR_FULL;
    }
    return esp_ota_begin(s_part, size, &s_handle) == ESP_OK ? MC_OK : MC_ERR_IO;
}

mc_err_t mc_ota_port_write(const void *data, size_t len)
{
    return esp_ota_write(s_handle, data, len) == ESP_OK ? MC_OK : MC_ERR_IO;
}

mc_err_t mc_ota_port_end(bool commit)
{
    if (!commit) {
        esp_ota_abort(s_handle);
        return MC_OK;
    }
    esp_err_t e = esp_ota_end(s_handle); /* checks the image header and its own checksum */
    if (e == ESP_OK) {
        e = esp_ota_set_boot_partition(s_part);
    }
    if (e != ESP_OK) {
        MC_LOGE(TAG, "image not taken: %s", esp_err_to_name(e));
        return MC_ERR_INVALID_ARG;
    }
    return MC_OK;
}

mc_err_t mc_ota_port_restart(void)
{
    MC_LOGI(TAG, "restarting into the new version");
    vTaskDelay(pdMS_TO_TICKS(500)); /* let the log and the display finish */
    esp_restart();
    return MC_OK;
}

void mc_ota_port_confirm(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        MC_LOGI(TAG, "new version confirmed");
    }
}
