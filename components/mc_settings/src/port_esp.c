#include "nvs.h"
#include "nvs_flash.h"

#include "mc_log.h"
#include "mc_settings_port.h"

static const char *TAG = "mc_settings";

static mc_err_t map_err(esp_err_t e)
{
    switch (e) {
    case ESP_OK: return MC_OK;
    case ESP_ERR_NVS_NOT_FOUND: return MC_ERR_NOT_FOUND;
    case ESP_ERR_NVS_INVALID_LENGTH: return MC_ERR_BUF_TOO_SMALL;
    case ESP_ERR_NVS_NOT_ENOUGH_SPACE: return MC_ERR_FULL;
    case ESP_ERR_NO_MEM: return MC_ERR_NO_MEM;
    default: return MC_ERR_IO;
    }
}

mc_err_t mc_settings_port_init(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        MC_LOGW(TAG, "NVS unreadable (%s), erasing it", esp_err_to_name(e));
        nvs_flash_erase();
        e = nvs_flash_init();
    }
    return map_err(e);
}

mc_err_t mc_settings_port_get(const char *ns, const char *key, void *buf, size_t *len)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(ns, NVS_READONLY, &h);
    if (e != ESP_OK) {
        return map_err(e);
    }
    e = nvs_get_blob(h, key, buf, len);
    if (e == ESP_ERR_NVS_INVALID_LENGTH) {
        /* Report the needed size like the host port does. */
        nvs_get_blob(h, key, NULL, len);
    }
    nvs_close(h);
    return map_err(e);
}

mc_err_t mc_settings_port_set(const char *ns, const char *key, const void *buf, size_t len)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(ns, NVS_READWRITE, &h);
    if (e != ESP_OK) {
        return map_err(e);
    }
    e = nvs_set_blob(h, key, buf, len);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return map_err(e);
}

mc_err_t mc_settings_port_erase(const char *ns, const char *key)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(ns, NVS_READWRITE, &h);
    if (e != ESP_OK) {
        return map_err(e);
    }
    e = nvs_erase_key(h, key);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return map_err(e);
}

mc_err_t mc_settings_port_erase_all(const char *ns)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(ns, NVS_READWRITE, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND) {
        return MC_OK; /* namespace never written */
    }
    if (e != ESP_OK) {
        return map_err(e);
    }
    e = nvs_erase_all(h);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return map_err(e);
}
