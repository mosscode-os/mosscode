/* Files of apps: own folder /sd/data/<id> (read and write), shared books in
 * /sd/books (read only). */
#include <stdio.h>
#include <string.h>

#include "mc_fs.h"

static mc_err_t app_path(const char *app_id, int area, const char *name, char out[MC_FS_PATH_MAX])
{
    if ((area != MC_FS_APP_DATA && area != MC_FS_APP_BOOKS) || !mc_app_id_valid(app_id)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!mc_fs_mounted("sd")) {
        return MC_ERR_NOT_SUPPORTED;
    }
    int n = area == MC_FS_APP_DATA ? snprintf(out, MC_FS_PATH_MAX, "/sd/data/%s%s%s", app_id, name ? "/" : "",
                                               name ? name : "")
                                    : snprintf(out, MC_FS_PATH_MAX, "/sd/books%s%s", name ? "/" : "", name ? name : "");
    if (n <= 0 || n >= MC_FS_PATH_MAX || (name && strchr(name, '/')) || !mc_fs_path_valid(out)) {
        return MC_ERR_INVALID_ARG;
    }
    return MC_OK;
}

mc_err_t mc_fs_app_read(const char *app_id, int area, const char *name, uint32_t offset, void *buf,
                        size_t size, size_t *got)
{
    char path[MC_FS_PATH_MAX];
    mc_err_t err = app_path(app_id, area, name, path);
    return err == MC_OK ? mc_fs_read_at(path, offset, buf, size, got) : err;
}

mc_err_t mc_fs_app_size(const char *app_id, int area, const char *name, uint32_t *size)
{
    char path[MC_FS_PATH_MAX];
    mc_fs_stat_t st;
    mc_err_t err = app_path(app_id, area, name, path);
    if (err == MC_OK) {
        err = mc_fs_stat(path, &st);
    }
    if (err == MC_OK && st.is_dir) {
        err = MC_ERR_NOT_FOUND;
    }
    if (err == MC_OK) {
        *size = st.size;
    }
    return err;
}

mc_err_t mc_fs_app_list(const char *app_id, int area, uint32_t index, char *name, size_t name_size,
                        uint32_t *size)
{
    char dir[MC_FS_PATH_MAX], found[MC_FS_NAME_MAX];
    mc_err_t err = app_path(app_id, area, NULL, dir);
    if (err == MC_OK) {
        err = mc_fs_file_at(dir, index, found, size);
    }
    if (err == MC_OK) {
        if (strlen(found) >= name_size) {
            return MC_ERR_BUF_TOO_SMALL;
        }
        memcpy(name, found, strlen(found) + 1);
    }
    return err;
}

mc_err_t mc_fs_app_write(const char *app_id, const char *name, const void *data, size_t len)
{
    char path[MC_FS_PATH_MAX];
    mc_err_t err = app_path(app_id, MC_FS_APP_DATA, NULL, path);
    if (err == MC_OK) {
        err = mc_fs_mkdir(path);
    }
    if (err == MC_OK) {
        err = app_path(app_id, MC_FS_APP_DATA, name, path);
    }
    if (err == MC_OK && strlen(path) + 4 >= MC_FS_PATH_MAX) {
        err = MC_ERR_INVALID_ARG; /* no room for the temporary name */
    }
    return err == MC_OK ? mc_fs_write_file(path, data, len) : err;
}

mc_err_t mc_fs_app_writer_open(const char *app_id, const char *name, mc_fs_writer_t **out)
{
    char path[MC_FS_PATH_MAX];
    mc_err_t err = app_path(app_id, MC_FS_APP_DATA, NULL, path);
    if (err == MC_OK) {
        err = mc_fs_mkdir(path);
    }
    if (err == MC_OK) {
        err = app_path(app_id, MC_FS_APP_DATA, name, path);
    }
    return err == MC_OK ? mc_fs_writer_open(path, out) : err;
}

mc_err_t mc_fs_app_remove(const char *app_id, const char *name)
{
    char path[MC_FS_PATH_MAX];
    mc_fs_stat_t st;
    mc_err_t err = app_path(app_id, MC_FS_APP_DATA, name, path);
    if (err == MC_OK) {
        err = mc_fs_stat(path, &st);
    }
    if (err == MC_OK && st.is_dir) {
        err = MC_ERR_INVALID_ARG;
    }
    return err == MC_OK ? mc_fs_remove(path) : err;
}

