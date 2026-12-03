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
    CHECK(mc_fs_path_valid("/sd/books/Die Verwandlung – Kafka.txt"));
    CHECK(!mc_fs_path_valid("/sd/a\\b"));
    CHECK(!mc_fs_path_valid("/sd/a:b"));
    CHECK(!mc_fs_path_valid("/sd/a\tb"));
    CHECK(!mc_fs_path_valid("/sd/ a"));
    CHECK(!mc_fs_path_valid("/sd/a."));
    CHECK(mc_fs_path_valid("/sd/a.mcfsbak")); /* legacy names remain addressable */
    CHECK(!mc_fs_path_valid("/sd/..."));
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
    /* Existing .tmp files belong to the user, not to a writer for their base name. */
    CHECK_EQ(mc_fs_write_file("/sd/a/collision.tmp", "keep", 4), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/a/collision", "new", 3), MC_OK);
    char testbuf[8];
    size_t testlen = 0;
    CHECK_EQ(mc_fs_read_file("/sd/a/collision.tmp", testbuf, sizeof(testbuf), &testlen), MC_OK);
    CHECK(testlen == 4 && memcmp(testbuf, "keep", 4) == 0);
    CHECK_EQ(mc_fs_remove("/sd/a/collision"), MC_OK);
    CHECK_EQ(mc_fs_remove("/sd/a/collision.tmp"), MC_OK);
    mc_fs_writer_t *one = NULL, *two = NULL;
    CHECK_EQ(mc_fs_writer_open("/sd/a/same", &one), MC_OK);
    CHECK_EQ(mc_fs_writer_open("/sd/a/same", &two), MC_ERR_INVALID_STATE);
    if (two) mc_fs_writer_abort(two);
    if (one) mc_fs_writer_abort(one);
    /* A stale partial temporary marker does not block a later write. */
    char partial[128];
    snprintf(partial, sizeof(partial), "%s/a/.mcfs-00000001.tmp", g_test_sd_root);
    FILE *partial_file = fopen(partial, "wb");
    CHECK(partial_file != NULL);
    if (partial_file) { fputs("partial", partial_file); fclose(partial_file); }
    CHECK_EQ(mc_fs_write_file("/sd/a/after_crash", "ok", 2), MC_OK);
    CHECK(access(partial, F_OK) == 0);
    CHECK_EQ(unlink(partial), 0);
    CHECK_EQ(mc_fs_remove("/sd/a/after_crash"), MC_OK);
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

    /* Simulate power loss after moving the old file aside, and after the
     * new file has been installed. Mount must recover the right version. */
    char original[128], backup[144], journal[144];
    snprintf(original, sizeof(original), "%s/a/w.bin", g_test_sd_root);
    snprintf(backup, sizeof(backup), "%s.mcfsbak", original);
    snprintf(journal, sizeof(journal), "%s.mcfsjournal", original);
    mc_fs_unmount("sd");
    char foreign[128];
    snprintf(foreign, sizeof(foreign), "%s/a/foreign.mcfsbak", g_test_sd_root);
    FILE *foreign_file = fopen(foreign, "wb");
    CHECK(foreign_file != NULL);
    if (foreign_file) { fputs("user data", foreign_file); fclose(foreign_file); }
    CHECK_EQ(rename(original, backup), 0);
    FILE *marker = fopen(journal, "wb");
    CHECK(marker != NULL);
    if (marker) { fputs("mosscode-fs-v1\n", marker); fclose(marker); }
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
    CHECK(access(foreign, F_OK) == 0); /* no journal: leave foreign files alone */
    CHECK_EQ(unlink(foreign), 0);
    CHECK_EQ(mc_fs_read_file("/sd/a/w.bin", buf, sizeof(buf), &len), MC_OK);
    CHECK(len == 4 && memcmp(buf, "1234", 4) == 0);
    mc_fs_unmount("sd");
    CHECK_EQ(rename(original, backup), 0);
    marker = fopen(journal, "wb");
    CHECK(marker != NULL);
    if (marker) { fputs("mosscode-fs-v1\n", marker); fclose(marker); }
    FILE *new_file = fopen(original, "wb");
    CHECK(new_file != NULL);
    if (new_file) { CHECK_EQ(fwrite("new", 1, 3, new_file), 3); fclose(new_file); }
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
    CHECK_EQ(mc_fs_read_file("/sd/a/w.bin", buf, sizeof(buf), &len), MC_OK);
    CHECK(len == 3 && memcmp(buf, "new", 3) == 0);
    CHECK(access(backup, F_OK) != 0);
    CHECK_EQ(mc_fs_write_file("/sd/a/w.bin", "1234", 4), MC_OK);

    /* A cut-off marker never got as far as moving the original aside: mount
     * removes it, so it no longer blocks writes. Next to a backup it stays. */
    mc_fs_unmount("sd");
    marker = fopen(journal, "wb");
    CHECK(marker != NULL);
    if (marker) { fputs("mosscode-f", marker); fclose(marker); }
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
    CHECK(access(journal, F_OK) != 0);
    CHECK_EQ(mc_fs_write_file("/sd/a/w.bin", "1234", 4), MC_OK);
    mc_fs_unmount("sd");
    marker = fopen(journal, "wb"); /* empty */
    CHECK(marker != NULL);
    if (marker) fclose(marker);
    FILE *old_file = fopen(backup, "wb");
    CHECK(old_file != NULL);
    if (old_file) { fputs("old", old_file); fclose(old_file); }
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
    CHECK(access(journal, F_OK) == 0);
    CHECK_EQ(mc_fs_write_file("/sd/a/w.bin", "5678", 4), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_fs_read_file("/sd/a/w.bin", buf, sizeof(buf), &len), MC_OK);
    CHECK(len == 4 && memcmp(buf, "1234", 4) == 0);
    CHECK_EQ(unlink(journal), 0);
    CHECK_EQ(unlink(backup), 0);

    int n = 0;
    CHECK_EQ(mc_fs_list("/sd/a", count_cb, &n), MC_OK);
    CHECK_EQ(n, 2); /* b, w.bin */
    CHECK_EQ(mc_fs_list("/sd/none", count_cb, &n), MC_ERR_NOT_FOUND);

    /* files by name, directories left out */
    char name[MC_FS_NAME_MAX];
    uint32_t size = 0;
    CHECK_EQ(mc_fs_write_file("/sd/a/z.txt", "1", 1), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/a/Ärger.txt", "22", 2), MC_OK);
    CHECK_EQ(mc_fs_file_at("/sd/a", 0, name, &size), MC_OK);
    CHECK_STR(name, "w.bin");
    CHECK_EQ(size, 4);
    CHECK_EQ(mc_fs_file_at("/sd/a", 1, name, &size), MC_OK);
    CHECK_STR(name, "z.txt");
    CHECK_EQ(mc_fs_file_at("/sd/a", 2, name, &size), MC_OK);
    CHECK_STR(name, "Ärger.txt"); /* bytewise: UTF-8 after ASCII */
    CHECK_EQ(mc_fs_file_at("/sd/a", 3, name, &size), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_remove("/sd/a/z.txt"), MC_OK);
    CHECK_EQ(mc_fs_remove("/sd/a/Ärger.txt"), MC_OK);

    CHECK_EQ(mc_fs_rename("/sd/a/w.bin", "/sd/a/b/c/f.txt"), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_fs_rename("/sd/a/w.bin", "/sd/a/v.bin"), MC_OK);
    CHECK_EQ(mc_fs_rename("/sd", "/sd/x"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_remove("/sd/a"), MC_ERR_INVALID_STATE); /* not empty */
    CHECK_EQ(mc_fs_remove("/sd"), MC_ERR_DENIED);
    char reserved[128];
    snprintf(reserved, sizeof(reserved), "%s/a/foreign.mcfsbak", g_test_sd_root);
    FILE *reserved_file = fopen(reserved, "wb");
    CHECK(reserved_file != NULL);
    if (reserved_file) { fputs("foreign", reserved_file); fclose(reserved_file); }
    CHECK_EQ(mc_fs_remove_tree("/sd/a"), MC_OK);
    CHECK_EQ(mc_fs_stat("/sd/a", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_remove_tree("/sd/a"), MC_OK); /* already gone */
}

/* Files of apps: own folder and the shared books, nothing else. */
void test_fs_app(void)
{
    char buf[32], name[MC_FS_NAME_MAX];
    size_t got = 0;
    uint32_t size = 0;
    CHECK_EQ(mc_fs_app_list("de.a", MC_FS_APP_DATA, 0, name, sizeof(name), &size), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_app_write("de.a", "notes.txt", "hallo", 5, 0), MC_OK);
    CHECK_EQ(mc_fs_app_write("de.a", "b.txt", "x", 1, 0), MC_OK);
    CHECK_EQ(mc_fs_app_read("de.a", MC_FS_APP_DATA, "notes.txt", 1, buf, sizeof(buf), &got), MC_OK);
    CHECK(got == 4 && memcmp(buf, "allo", 4) == 0);
    CHECK_EQ(mc_fs_app_size("de.a", MC_FS_APP_DATA, "notes.txt", &size), MC_OK);
    CHECK_EQ(size, 5);
    CHECK_EQ(mc_fs_app_list("de.a", MC_FS_APP_DATA, 0, name, sizeof(name), &size), MC_OK);
    CHECK_STR(name, "b.txt");
    CHECK_EQ(mc_fs_app_list("de.a", MC_FS_APP_DATA, 1, name, 4, &size), MC_ERR_BUF_TOO_SMALL);
    /* other apps' folders and paths out of the folder are unreachable */
    CHECK_EQ(mc_fs_app_read("de.b", MC_FS_APP_DATA, "notes.txt", 0, buf, sizeof(buf), &got), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_app_read("de.b", MC_FS_APP_DATA, "../de.a/notes.txt", 0, buf, sizeof(buf), &got),
             MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_app_read("de.b", MC_FS_APP_DATA, "..", 0, buf, sizeof(buf), &got), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_app_write("de.a", "a/b", "x", 1, 0), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_app_read("Bad", MC_FS_APP_DATA, "x", 0, buf, sizeof(buf), &got), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_app_read("de.a", 7, "x", 0, buf, sizeof(buf), &got), MC_ERR_INVALID_ARG);
    /* books: read only */
    CHECK_EQ(mc_fs_mkdir("/sd/books"), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/books/Ein Buch.txt", "Es war einmal", 13), MC_OK);
    CHECK_EQ(mc_fs_app_list("de.a", MC_FS_APP_BOOKS, 0, name, sizeof(name), &size), MC_OK);
    CHECK_STR(name, "Ein Buch.txt");
    CHECK_EQ(size, 13);
    CHECK_EQ(mc_fs_app_read("de.a", MC_FS_APP_BOOKS, "Ein Buch.txt", 7, buf, 5, &got), MC_OK);
    CHECK(got == 5 && memcmp(buf, "einma", 5) == 0);
    CHECK_EQ(mc_fs_app_remove("de.a", "notes.txt"), MC_OK);
    CHECK_EQ(mc_fs_app_remove("de.a", "notes.txt"), MC_ERR_NOT_FOUND);

    /* data quota: all files together; replacing counts the new size */
    uint64_t used = 0;
    CHECK_EQ(mc_fs_app_usage("de.a", &used), MC_OK);
    CHECK_EQ(used, 1); /* b.txt */
    CHECK_EQ(mc_fs_app_usage("de.none", &used), MC_OK);
    CHECK_EQ(used, 0);
    CHECK_EQ(mc_fs_app_write("de.a", "q.txt", "12345678", 8, 10), MC_OK);
    CHECK_EQ(mc_fs_app_write("de.a", "q.txt", "123456789", 9, 10), MC_OK);  /* replaces: 1 + 9 */
    CHECK_EQ(mc_fs_app_write("de.a", "q.txt", "1234567890", 10, 10), MC_ERR_QUOTA);
    CHECK_EQ(mc_fs_app_write("de.a", "r.txt", "1", 1, 10), MC_ERR_QUOTA);   /* full */
    CHECK_EQ(mc_fs_app_size("de.a", MC_FS_APP_DATA, "q.txt", &size), MC_OK);
    CHECK_EQ(size, 9); /* the refused write left the old file */
    mc_fs_writer_t *w = NULL;
    CHECK_EQ(mc_fs_app_writer_open("de.a", "q.txt", 12, &w), MC_OK); /* room: 11 */
    CHECK_EQ(mc_fs_writer_append(w, "123456", 6), MC_OK);
    CHECK_EQ(mc_fs_writer_append(w, "123456", 6), MC_ERR_QUOTA);
    CHECK_EQ(mc_fs_writer_commit(w), MC_ERR_IO); /* a failed writer never commits */
    CHECK_EQ(mc_fs_app_size("de.a", MC_FS_APP_DATA, "q.txt", &size), MC_OK);
    CHECK_EQ(size, 9);
    CHECK_EQ(mc_fs_app_writer_open("de.a", "new.bin", 10, &w), MC_ERR_QUOTA);
    CHECK_EQ(mc_fs_app_usage("de.a", &used), MC_OK);
    CHECK_EQ(used, 10);
    CHECK_EQ(mc_fs_remove_tree("/sd/books"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/data"), MC_OK);
    /* without a card */
    mc_fs_unmount("sd");
    CHECK_EQ(mc_fs_app_write("de.a", "x", "1", 1, 0), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
}
