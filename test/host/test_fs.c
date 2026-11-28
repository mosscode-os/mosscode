#include <stdlib.h>
#include <unistd.h>

#include "mc_fs.h"
#include "mc_test.h"

/* Native directory behind "/sd" for test_fs and test_pkg (removed at the end of test_pkg). */
char g_test_sd_root[64];

static bool count_cb(void *ctx, const char *name, const mc_fs_stat_t *st)
{
    (void)name;
    (void)st;
    (*(int *)ctx)++;
    return true;
}

void test_fs(void)
{
    CHECK(mc_fs_path_valid("/sd"));
    CHECK(mc_fs_path_valid("/sd/apps/de.x/app.spore"));
    CHECK(mc_fs_path_valid("/sd/.prev"));
    CHECK(!mc_fs_path_valid("sd/x"));
    CHECK(!mc_fs_path_valid("/sd/../etc"));
    CHECK(!mc_fs_path_valid("/sd/./x"));
    CHECK(!mc_fs_path_valid("/sd//x"));
    CHECK(!mc_fs_path_valid("/sd/x/"));
    CHECK(!mc_fs_path_valid("/sd/a b"));
    CHECK(!mc_fs_path_valid("/sd/a\\b"));
    CHECK(!mc_fs_path_valid("/"));
    CHECK(!mc_fs_path_valid("/sd/1/2/3/4/5/6/7/8/9"));

    snprintf(g_test_sd_root, sizeof(g_test_sd_root), "/tmp/mc_test_sd_XXXXXX");
    CHECK(mkdtemp(g_test_sd_root) != NULL);
    CHECK_EQ(mc_fs_stat("/sd/x", &(mc_fs_stat_t){0}), MC_ERR_NOT_FOUND); /* not mounted */
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_ERR_INVALID_STATE);
    CHECK(mc_fs_mounted("sd"));
    CHECK(!mc_fs_mounted("flash"));

    CHECK_EQ(mc_fs_mkdir("/sd/a/b/c"), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/a/b"), MC_OK); /* exists */
    CHECK_EQ(mc_fs_write_file("/sd/a/b/c/f.txt", "hello", 5), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/a/b/c/f.txt", "hello world", 11), MC_OK); /* replaces */
    CHECK_EQ(mc_fs_mkdir("/sd/a/b/c/f.txt"), MC_ERR_INVALID_STATE);         /* a file is in the way */
    mc_fs_stat_t st;
    CHECK_EQ(mc_fs_stat("/sd/a/b/c/f.txt", &st), MC_OK);
    CHECK(!st.is_dir);
    CHECK_EQ(st.size, 11);
    CHECK_EQ(mc_fs_stat("/sd/a", &st), MC_OK);
    CHECK(st.is_dir);
    char buf[32];
    size_t len = 0;
    CHECK_EQ(mc_fs_read_file("/sd/a/b/c/f.txt", buf, sizeof(buf), &len), MC_OK);
    CHECK_EQ(len, 11);
    CHECK(memcmp(buf, "hello world", 11) == 0);
    CHECK_EQ(mc_fs_read_file("/sd/a/b/c/f.txt", buf, 4, &len), MC_ERR_BUF_TOO_SMALL);
    CHECK_EQ(len, 11);
    CHECK_EQ(mc_fs_read_at("/sd/a/b/c/f.txt", 6, buf, 10, &len), MC_OK);
    CHECK_EQ(len, 5);
    CHECK(memcmp(buf, "world", 5) == 0);
    CHECK_EQ(mc_fs_read_file("/sd/a/none", buf, sizeof(buf), &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_read_file("/sd/../x", buf, sizeof(buf), &len), MC_ERR_INVALID_ARG);

    /* writer: abort leaves nothing behind, commit swaps in */
    mc_fs_writer_t *w;
    CHECK_EQ(mc_fs_writer_open("/sd/a/w.bin", &w), MC_OK);
    CHECK_EQ(mc_fs_writer_append(w, "12", 2), MC_OK);
    mc_fs_writer_abort(w);
    CHECK_EQ(mc_fs_stat("/sd/a/w.bin", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_stat("/sd/a/w.bin.tmp", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_writer_open("/sd/a/w.bin", &w), MC_OK);
    CHECK_EQ(mc_fs_writer_append(w, "12", 2), MC_OK);
    CHECK_EQ(mc_fs_writer_append(w, "34", 2), MC_OK);
    CHECK_EQ(mc_fs_writer_commit(w), MC_OK);
    CHECK_EQ(mc_fs_read_file("/sd/a/w.bin", buf, sizeof(buf), &len), MC_OK);
    CHECK(len == 4 && memcmp(buf, "1234", 4) == 0);

    int n = 0;
    CHECK_EQ(mc_fs_list("/sd/a", count_cb, &n), MC_OK);
    CHECK_EQ(n, 2); /* b, w.bin */
    CHECK_EQ(mc_fs_list("/sd/none", count_cb, &n), MC_ERR_NOT_FOUND);

    CHECK_EQ(mc_fs_rename("/sd/a/w.bin", "/sd/a/b/c/f.txt"), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_fs_rename("/sd/a/w.bin", "/sd/a/v.bin"), MC_OK);
    CHECK_EQ(mc_fs_rename("/sd", "/sd/x"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_remove("/sd/a"), MC_ERR_INVALID_STATE); /* not empty */
    CHECK_EQ(mc_fs_remove("/sd"), MC_ERR_DENIED);
    CHECK_EQ(mc_fs_remove_tree("/sd/a"), MC_OK);
    CHECK_EQ(mc_fs_stat("/sd/a", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_remove_tree("/sd/a"), MC_OK); /* already gone */
}
