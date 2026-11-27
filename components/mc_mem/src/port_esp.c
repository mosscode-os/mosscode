#include "esp_heap_caps.h"

#include "mc_mem_port.h"

void *mc_mem_port_alloc(mc_mem_kind_t kind, size_t size)
{
    uint32_t caps = kind == MC_MEM_PSRAM ? (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                                         : (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return heap_caps_malloc(size, caps);
}

void mc_mem_port_free(void *ptr)
{
    heap_caps_free(ptr);
}
