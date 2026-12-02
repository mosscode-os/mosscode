/*
 * Forced into M5UnitUnified's RMT GPIO adapter (adapter_gpio_v2.cpp) only:
 * memory belongs to mc_mem, so the adapter must not call heap_caps_*
 * (layers.conf). It allocates a receive buffer only for GPIO units, never
 * for the I2C NFC chip; plain malloc/free keep it linkable.
 */
#pragma once

#include <stdlib.h>

#include "esp_heap_caps.h"

#define heap_caps_malloc(size, caps) malloc(size)
#define heap_caps_free(ptr) free(ptr)
