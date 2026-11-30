/* microSD on the PaperMono: SDMMC host, 4-bit bus, FAT with long names. */
#include "driver/sdmmc_host.h"
#include "esp_vfs_fat.h"
#include "mc_board.h"
#include "mc_fs.h"
#include "mc_log.h"
#include "sdmmc_cmd.h"

static const char *TAG = "mc_fs";
static const char *SD_ROOT = "/sdcard";
static sdmmc_card_t *s_card;

mc_err_t mc_fs_mount_sd(void)
{
    if (s_card) {
        return MC_ERR_INVALID_STATE;
    }
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = MC_BOARD_SD_CLK;
    slot.cmd = MC_BOARD_SD_CMD;
    slot.d0 = MC_BOARD_SD_D0;
    slot.d1 = MC_BOARD_SD_D1;
    slot.d2 = MC_BOARD_SD_D2;
    slot.d3 = MC_BOARD_SD_D3;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_vfs_fat_sdmmc_mount_config_t cfg = {
        .format_if_mount_failed = false, /* never wipe a card the user brought */
        .max_files = 16, /* recovery may traverse the full directory depth */
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t e = esp_vfs_fat_sdmmc_mount(SD_ROOT, &host, &slot, &cfg, &s_card);
    if (e != ESP_OK) {
        MC_LOGE(TAG, "microSD not mounted: %s", esp_err_to_name(e));
        s_card = NULL;
        return MC_ERR_IO;
    }
    MC_LOGI(TAG, "microSD %s, %llu MiB", s_card->cid.name,
            (unsigned long long)s_card->csd.capacity * s_card->csd.sector_size / (1024 * 1024));
    mc_err_t err = mc_fs_mount("sd", SD_ROOT);
    if (err != MC_OK) {
        esp_vfs_fat_sdcard_unmount(SD_ROOT, s_card);
        s_card = NULL;
    }
    return err;
}
