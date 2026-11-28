/*
 * File system service (L3), owner of the SD card (and later the flash
 * storage). OS paths start with a volume: "/sd/apps/de.example.app/app.spore".
 * Every path segment consists of [A-Za-z0-9._-] and is neither "." nor "..",
 * so a path cannot leave its volume. The device mounts the card as FAT
 * (long names); the host maps a volume to a directory.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_FS_PATH_MAX 128  /* incl. NUL */
#define MC_FS_NAME_MAX 64   /* one segment incl. NUL */
#define MC_FS_DEPTH_MAX 8   /* segments below the volume */

typedef struct {
    bool is_dir;
    uint32_t size;
} mc_fs_stat_t;

/** Makes @p volume ("sd") available, backed by the native directory @p root. */
mc_err_t mc_fs_mount(const char *volume, const char *root);
void mc_fs_unmount(const char *volume);
bool mc_fs_mounted(const char *volume);

#ifdef ESP_PLATFORM
/** Mounts the microSD card (SDMMC, 4 bit, FAT) as volume "sd". The board
 *  must have powered the card. */
mc_err_t mc_fs_mount_sd(void);
#endif

/** True if @p path is a well-formed OS path (volume need not be mounted). */
bool mc_fs_path_valid(const char *path);

mc_err_t mc_fs_stat(const char *path, mc_fs_stat_t *out);

/** Reads up to @p size bytes at @p offset; @p got receives the count. */
mc_err_t mc_fs_read_at(const char *path, uint32_t offset, void *buf, size_t size, size_t *got);

/** Reads a whole file. MC_ERR_BUF_TOO_SMALL if it is larger than @p size. */
mc_err_t mc_fs_read_file(const char *path, void *buf, size_t size, size_t *len);

/** Replaces a file: writes "<path>.tmp" first, then swaps it in. */
mc_err_t mc_fs_write_file(const char *path, const void *data, size_t len);

/* Writing in pieces, e.g. a download: create, append, then commit (swaps
 * the file in like mc_fs_write_file) or abort (removes it). */
typedef struct mc_fs_writer mc_fs_writer_t;
mc_err_t mc_fs_writer_open(const char *path, mc_fs_writer_t **out);
mc_err_t mc_fs_writer_append(mc_fs_writer_t *w, const void *data, size_t len);
mc_err_t mc_fs_writer_commit(mc_fs_writer_t *w);
void mc_fs_writer_abort(mc_fs_writer_t *w);

/** Creates a directory and its parents. MC_OK if it exists. */
mc_err_t mc_fs_mkdir(const char *path);

/** Removes a file or an empty directory. */
mc_err_t mc_fs_remove(const char *path);

/** Removes a file or a directory with everything in it. MC_OK if missing. */
mc_err_t mc_fs_remove_tree(const char *path);

/** Renames within a volume. MC_ERR_INVALID_STATE if @p to exists. */
mc_err_t mc_fs_rename(const char *from, const char *to);

/** Called per entry (not "." and ".."); return false to stop. */
typedef bool (*mc_fs_list_cb_t)(void *ctx, const char *name, const mc_fs_stat_t *st);

/** Lists a directory in unspecified order. Entries with invalid names are skipped. */
mc_err_t mc_fs_list(const char *dir, mc_fs_list_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
