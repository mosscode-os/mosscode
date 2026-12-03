/*
 * File system service (L3), owner of the SD card and the flash storage.
 * OS paths start with a volume: "/sd/apps/de.example.app/app.spore",
 * "/flash/...".
 * A path segment may hold any printable character (UTF-8 too) except
 * / \ : * ? " < > |, is neither "." nor "..", and does not start with a
 * space or end with a space or dot. So a path cannot leave its volume.
 * The device mounts the card as FAT
 * (long names) and the partition "storage" as LittleFS (power-loss safe,
 * wear levelling); the host maps a volume to a directory.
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
/** Unmounts the card (it was taken out); open files of it fail from then on. */
void mc_fs_unmount_sd(void);
/** Mounts the flash partition "storage" (LittleFS) as volume "flash"; an
 *  empty or unreadable partition is formatted first. */
mc_err_t mc_fs_mount_flash(void);
/** Size and use of the flash volume in bytes. */
mc_err_t mc_fs_flash_info(size_t *total, size_t *used);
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
/** Limits the file to @p room bytes (0 = no limit); appending past it fails with MC_ERR_QUOTA. */
void mc_fs_writer_set_room(mc_fs_writer_t *w, uint64_t room);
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

#define MC_FS_SORTED_MAX 128 /* files mc_fs_file_at() considers */

/**
 * File number @p index (0-based) of a directory, sorted by name (bytewise),
 * directories left out. MC_ERR_NOT_FOUND past the end.
 */
mc_err_t mc_fs_file_at(const char *dir, uint32_t index, char name[MC_FS_NAME_MAX], uint32_t *size);

/* ---- files of apps -------------------------------------------------------
 * MC_FS_APP_DATA: the app's own folder /sd/data/<id> (read, write, remove);
 * MC_FS_APP_BOOKS: the shared /sd/books (read only). @p name is a plain file
 * name. MC_ERR_NOT_SUPPORTED without a card. (Same values as mc_fs_area_t of
 * the gate.) @p quota limits all files of the data folder together (bytes,
 * 0 = no limit): writing past it fails with MC_ERR_QUOTA, replacing a file
 * counts its new size instead of the old one.
 */
#define MC_FS_APP_DATA 0
#define MC_FS_APP_BOOKS 1

mc_err_t mc_fs_app_read(const char *app_id, int area, const char *name, uint32_t offset, void *buf, size_t size,
                        size_t *got);
mc_err_t mc_fs_app_size(const char *app_id, int area, const char *name, uint32_t *size);
mc_err_t mc_fs_app_list(const char *app_id, int area, uint32_t index, char *name, size_t name_size, uint32_t *size);
mc_err_t mc_fs_app_write(const char *app_id, const char *name, const void *data, size_t len, uint64_t quota);
mc_err_t mc_fs_app_remove(const char *app_id, const char *name);
/** Writing a file of the app's data folder in pieces (mc_fs_writer_*). */
mc_err_t mc_fs_app_writer_open(const char *app_id, const char *name, uint64_t quota, mc_fs_writer_t **out);
/** Bytes in the app's data folder (files only). 0 if it does not exist yet. */
mc_err_t mc_fs_app_usage(const char *app_id, uint64_t *bytes);

#ifdef __cplusplus
}
#endif
