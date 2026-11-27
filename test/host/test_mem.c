#include <stdint.h>

#include "mc_mem.h"
#include "mc_test.h"

void test_mem(void)
{
    mc_mem_quota_t q;
    mc_mem_quota_init(&q, "test.mem", 0, 100);

    CHECK(mc_mem_alloc(&q, MC_MEM_INTERNAL, 1) == NULL); /* no internal quota */

    void *a = mc_mem_alloc(&q, MC_MEM_PSRAM, 60);
    CHECK(a != NULL);
    CHECK_EQ((uintptr_t)a % 16, 0);
    CHECK_EQ(q.used[MC_MEM_PSRAM], 60);

    CHECK(mc_mem_alloc(&q, MC_MEM_PSRAM, 41) == NULL); /* would exceed 100 */
    CHECK_EQ(q.used[MC_MEM_PSRAM], 60);

    void *b = mc_mem_alloc(&q, MC_MEM_PSRAM, 40);
    CHECK(b != NULL);
    CHECK_EQ(q.used[MC_MEM_PSRAM], 100);
    CHECK_EQ(q.peak[MC_MEM_PSRAM], 100);

    mc_mem_free(&q, a);
    CHECK_EQ(q.used[MC_MEM_PSRAM], 40);
    CHECK_EQ(q.peak[MC_MEM_PSRAM], 100);
    mc_mem_free(&q, NULL);

    void *c = mc_mem_alloc(&q, MC_MEM_PSRAM, 10);
    CHECK(c != NULL);
    CHECK_EQ(mc_mem_release_all(&q), 2);
    CHECK_EQ(q.used[MC_MEM_PSRAM], 0);
    CHECK(q.blocks == NULL);
    CHECK_EQ(mc_mem_release_all(&q), 0);

    CHECK(mc_mem_alloc(&q, MC_MEM_PSRAM, 0) == NULL);
    CHECK(mc_mem_alloc(NULL, MC_MEM_PSRAM, 1) == NULL);
}

void test_mem_realloc(void)
{
    mc_mem_quota_t q;
    mc_mem_quota_init(&q, "test.realloc", 0, 100);

    char *p = mc_mem_realloc(&q, MC_MEM_PSRAM, NULL, 10);
    CHECK(p != NULL);
    CHECK_EQ(mc_mem_size(p), 10);
    memcpy(p, "abcdefghij", 10);

    char *r = mc_mem_realloc(&q, MC_MEM_INTERNAL, p, 40); /* keeps PSRAM */
    CHECK(r != NULL);
    CHECK_EQ(memcmp(r, "abcdefghij", 10), 0);
    CHECK_EQ(q.used[MC_MEM_PSRAM], 40);

    CHECK(mc_mem_realloc(&q, MC_MEM_PSRAM, r, 80) == NULL); /* 40 + 80 > 100 during the move */
    CHECK_EQ(mc_mem_size(r), 40);
    CHECK(mc_mem_realloc(&q, MC_MEM_PSRAM, r, 20) == r);

    CHECK(mc_mem_realloc(&q, MC_MEM_PSRAM, r, 0) == NULL);
    CHECK_EQ(q.used[MC_MEM_PSRAM], 0);
    CHECK_EQ(mc_mem_size(NULL), 0);
}
