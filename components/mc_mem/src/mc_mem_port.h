#pragma once

#include "mc_mem.h"

void *mc_mem_port_alloc(mc_mem_kind_t kind, size_t size);
void mc_mem_port_free(void *ptr);
