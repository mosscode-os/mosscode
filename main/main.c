#include "board_papermono.h"
#include "esp_core_dump.h"
#include "esp_system.h"
#include "mc_boot.h"
#include "mc_display.h"
#include "mc_log.h"
#include "mc_shell.h"

/* After a crash reset: book the crash for the app whose task crashed. */
static void book_last_crash(void)
{
    esp_reset_reason_t why = esp_reset_reason();
    if (why != ESP_RST_PANIC && why != ESP_RST_TASK_WDT && why != ESP_RST_INT_WDT) {
        return;
    }
    static esp_core_dump_summary_t summary;
    if (esp_core_dump_get_summary(&summary) == ESP_OK) {
        mc_err_t err = mc_shell_record_crash_by_task(summary.exc_task);
        MC_LOGW("boot", "last crash in task %s%s", summary.exc_task,
                err == MC_OK ? " (booked for its app)" : " (not an app)");
    }
    esp_core_dump_image_erase(); /* count it once */
}

void app_main(void)
{
    const mc_board_t *board = mc_board_papermono_init();
    mc_boot(board);
    book_last_crash();
    mc_board_papermono_start_confirm();
    mc_board_papermono_start_sd_watch();
    if (mc_display_ready()) {
        mc_display_ui_start_task();
        mc_board_papermono_start_touch();
    }
}
