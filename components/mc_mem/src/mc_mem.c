#include <stdint.h>
#include <string.h>

#include "mc_lock.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mem_port.h"

#define MEM_MAGIC 0x4D434D45u /* "MCME" */

struct mc_mem_block {
    mc_mem_block_t *prev;
    mc_mem_block_t *next;
    size_t size;
    uint32_t kind;
    uint32_t magic;
};

/* Header rounded up to 16 bytes, so user memory keeps 16-byte alignment. */
#define HDR_SIZE ((sizeof(mc_mem_block_t) + 15u) & ~(size_t)15u)

static const char *TAG = "mc_mem";
static mc_lock_t s_lock = MC_LOCK_INIT;

static const char *kind_name(mc_mem_kind_t kind)
{
    return kind == MC_MEM_PSRAM ? "psram" : "internal";
}

void mc_mem_quota_init(mc_mem_quota_t *q, const char *owner, size_t internal_limit, size_t psram_limit)
{
    memset(q, 0, sizeof(*q));
    if (owner) {
        strncpy(q->owner, owner, sizeof(q->owner) - 1);
    }
    q->limit[MC_MEM_INTERNAL] = internal_limit;
    q->limit[MC_MEM_PSRAM] = psram_limit;
}

void *mc_mem_alloc(mc_mem_quota_t *q, mc_mem_kind_t kind, size_t size)
{
    if (!q || (unsigned)kind >= MC_MEM_KINDS_ || size == 0 || size > SIZE_MAX - HDR_SIZE) {
        return NULL;
    }

    /* Reserve quota first, so concurrent allocations cannot overshoot it. */
    mc_lock(&s_lock);
    size_t used = q->used[kind];
    bool fits = used <= q->limit[kind] && size <= q->limit[kind] - used;
    if (fits) {
        q->used[kind] = used + size;
    }
    mc_unlock(&s_lock);

    if (!fits) {
        MC_LOGW(TAG, "%s: %s quota exceeded (want %u, used %u of %u)", q->owner, kind_name(kind),
                (unsigned)size, (unsigned)used, (unsigned)q->limit[kind]);
        return NULL;
    }

    mc_mem_block_t *b = mc_mem_port_alloc(kind, HDR_SIZE + size);
    mc_lock(&s_lock);
    if (!b) {
        q->used[kind] -= size;
    } else {
        b->size = size;
        b->kind = (uint32_t)kind;
        b->magic = MEM_MAGIC;
        b->prev = NULL;
        b->next = q->blocks;
        if (q->blocks) {
            q->blocks->prev = b;
        }
        q->blocks = b;
        if (q->used[kind] > q->peak[kind]) {
            q->peak[kind] = q->used[kind];
        }
    }
    mc_unlock(&s_lock);

    if (!b) {
        MC_LOGW(TAG, "%s: heap exhausted (%s, %u bytes)", q->owner, kind_name(kind), (unsigned)size);
        return NULL;
    }
    return (uint8_t *)b + HDR_SIZE;
}

/* Unlinks a block; caller holds s_lock. */
static void unlink_block(mc_mem_quota_t *q, mc_mem_block_t *b)
{
    if (b->prev) {
        b->prev->next = b->next;
    } else {
        q->blocks = b->next;
    }
    if (b->next) {
        b->next->prev = b->prev;
    }
    q->used[b->kind] -= b->size;
    b->magic = 0;
}

void mc_mem_free(mc_mem_quota_t *q, void *ptr)
{
    if (!q || !ptr) {
        return;
    }
    mc_mem_block_t *b = (mc_mem_block_t *)((uint8_t *)ptr - HDR_SIZE);
    mc_lock(&s_lock);
    bool valid = b->magic == MEM_MAGIC;
    if (valid) {
        unlink_block(q, b);
    }
    mc_unlock(&s_lock);

    if (!valid) {
        MC_LOGE(TAG, "%s: free of unknown or already freed block %p", q->owner, ptr);
        return;
    }
    mc_mem_port_free(b);
}

size_t mc_mem_size(const void *ptr)
{
    if (!ptr) {
        return 0;
    }
    const mc_mem_block_t *b = (const mc_mem_block_t *)((const uint8_t *)ptr - HDR_SIZE);
    return b->magic == MEM_MAGIC ? b->size : 0;
}

void *mc_mem_realloc(mc_mem_quota_t *q, mc_mem_kind_t kind, void *ptr, size_t size)
{
    if (!ptr) {
        return mc_mem_alloc(q, kind, size);
    }
    if (size == 0) {
        mc_mem_free(q, ptr);
        return NULL;
    }
    mc_mem_block_t *old = (mc_mem_block_t *)((uint8_t *)ptr - HDR_SIZE);
    if (old->magic != MEM_MAGIC) {
        MC_LOGE(TAG, "%s: realloc of unknown block %p", q ? q->owner : "?", ptr);
        return NULL;
    }
    if (size <= old->size) {
        return ptr; /* shrinking keeps the block; the quota stays charged */
    }
    void *p = mc_mem_alloc(q, (mc_mem_kind_t)old->kind, size);
    if (!p) {
        return NULL;
    }
    memcpy(p, ptr, old->size);
    mc_mem_free(q, ptr);
    return p;
}

size_t mc_mem_release_all(mc_mem_quota_t *q)
{
    size_t count = 0;
    for (;;) {
        mc_lock(&s_lock);
        mc_mem_block_t *b = q->blocks;
        if (b) {
            unlink_block(q, b);
        }
        mc_unlock(&s_lock);
        if (!b) {
            return count;
        }
        mc_mem_port_free(b);
        count++;
    }
}
