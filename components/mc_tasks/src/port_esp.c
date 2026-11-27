#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mc_tasks_port.h"

mc_err_t mc_tasks_port_spawn(const char *name, void (*fn)(void *), void *arg, uint32_t stack_bytes, int priority)
{
    /* ESP-IDF takes the stack depth in bytes. */
    BaseType_t ok = xTaskCreate(fn, name, stack_bytes, arg, (UBaseType_t)priority, NULL);
    return ok == pdPASS ? MC_OK : MC_ERR_NO_MEM;
}

void *mc_tasks_port_self(void)
{
    return xTaskGetCurrentTaskHandle();
}

void mc_tasks_port_exit(void)
{
    vTaskDelete(NULL);
}

void mc_tasks_port_sleep_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}
