#include "mc_board.h"
#include "mc_log.h"

static const char *TAG = "mc_board";
static i2c_master_bus_handle_t s_bus;

mc_err_t mc_board_i2c_init(void)
{
    if (s_bus) {
        return MC_OK;
    }
    i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = MC_BOARD_I2C_SDA,
        .scl_io_num = MC_BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t e = i2c_new_master_bus(&cfg, &s_bus);
    if (e != ESP_OK) {
        MC_LOGE(TAG, "I2C bus: %s", esp_err_to_name(e));
        return MC_ERR_IO;
    }
    return MC_OK;
}

i2c_master_bus_handle_t mc_board_i2c_bus(void)
{
    return s_bus;
}
