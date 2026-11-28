#include "board_papermono.h"
#include "mc_boot.h"
#include "mc_display.h"

void app_main(void)
{
    const mc_board_t *board = mc_board_papermono_init();
    mc_boot(board);
    if (mc_display_ready()) {
        mc_display_ui_start_task();
        mc_board_papermono_start_touch();
    }
}
