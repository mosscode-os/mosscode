#include <stdlib.h>

#include "mc_mem_port.h"

void *mc_mem_port_alloc(mc_mem_kind_t kind, size_t size)
{
    (void)kind;
    return malloc(size);
}

void mc_mem_port_free(void *ptr)
{
    free(ptr);
}
