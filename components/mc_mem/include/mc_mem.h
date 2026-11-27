/*
 * Memory service (L3): quota-checked allocations per owner (app or OS part).
 * Every block is tracked, so mc_mem_release_all() can free what an app
 * left behind when it stops.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MC_MEM_INTERNAL = 0, /**< internal SRAM, small quotas only */
    MC_MEM_PSRAM = 1,
    MC_MEM_KINDS_ = 2,
} mc_mem_kind_t;

typedef struct mc_mem_block mc_mem_block_t;

typedef struct {
    char owner[MC_APP_ID_MAX];
    size_t limit[MC_MEM_KINDS_];
    size_t used[MC_MEM_KINDS_];
    size_t peak[MC_MEM_KINDS_];
    mc_mem_block_t *blocks; /**< private: list of live blocks */
} mc_mem_quota_t;

/** Sets up an empty quota. A limit of 0 forbids that memory kind. */
void mc_mem_quota_init(mc_mem_quota_t *q, const char *owner, size_t internal_limit, size_t psram_limit);

/** Allocates @p size bytes, or returns NULL if the quota or the heap is exhausted. */
void *mc_mem_alloc(mc_mem_quota_t *q, mc_mem_kind_t kind, size_t size);

/**
 * Resizes a block like realloc(). With @p ptr NULL it allocates @p size bytes
 * of @p kind; an existing block keeps its kind. Returns NULL (old block
 * untouched) if the quota or the heap is exhausted. Size 0 frees the block.
 */
void *mc_mem_realloc(mc_mem_quota_t *q, mc_mem_kind_t kind, void *ptr, size_t size);

/** Size of a block from mc_mem_alloc(), 0 for NULL. */
size_t mc_mem_size(const void *ptr);

/** Frees a block from mc_mem_alloc() of the same quota. NULL is ignored. */
void mc_mem_free(mc_mem_quota_t *q, void *ptr);

/** Frees all live blocks of the quota and returns how many there were. */
size_t mc_mem_release_all(mc_mem_quota_t *q);

#ifdef __cplusplus
}
#endif
