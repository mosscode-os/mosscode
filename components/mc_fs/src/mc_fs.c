/* File system service on top of POSIX file calls (ESP-IDF VFS or the host). */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mc_fs.h"
#include "mc_lock.h"
#include "mc_log.h"

static const char *TAG = "mc_fs";

#define MAX_VOLUMES 2
#define VOLUME_MAX 8
#define ROOT_MAX 256
#define NATIVE_MAX (ROOT_MAX + MC_FS_PATH_MAX)

static struct {
    char name[VOLUME_MAX];
    char root[ROOT_MAX];
} s_volumes[MAX_VOLUMES];
static mc_lock_t s_lock = MC_LOCK_INIT;

struct mc_fs_writer {
    FILE *f;
    char path[MC_FS_PATH_MAX];
    bool failed;
};

/* Everything FAT allows in a name, except control characters; bytes from
 * 0x80 on (UTF-8) are fine. Never '/' or '\\', so a name is one segment. */
static bool name_char_ok(char c)
{
    unsigned char u = (unsigned char)c;
    return u >= 0x20 && u != 0x7F && !strchr("/\\:*?\"<>|", c);
}

static bool name_valid(const char *s, size_t n)
{
    if (n == 0 || n >= MC_FS_NAME_MAX || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.') ||
        s[0] == ' ' || s[n - 1] == ' ' || s[n - 1] == '.') {
        return false; /* FAT drops trailing dots and spaces: two names, one file */
    }
    for (size_t i = 0; i < n; i++) {
        if (!name_char_ok(s[i])) {
            return false;
        }
    }
    return true;
}

bool mc_fs_path_valid(const char *path)
{
    if (!path || path[0] != '/') {
        return false;
    }
    size_t len = strnlen(path, MC_FS_PATH_MAX);
    if (len >= MC_FS_PATH_MAX) {
        return false;
    }
    int segments = 0;
    const char *p = path + 1;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        if (!name_valid(p, n) || ++segments > MC_FS_DEPTH_MAX + 1) {
            return false;
        }
        if (!slash) {
            break;
        }
        p = slash + 1;
        if (!*p) {
            return false; /* trailing slash */
        }
    }
    return segments >= 1;
}

mc_err_t mc_fs_mount(const char *volume, const char *root)
{
    if (!volume || !root || !name_valid(volume, strlen(volume)) || strlen(volume) >= VOLUME_MAX ||
        strlen(root) >= ROOT_MAX || !root[0]) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_lock(&s_lock);
    for (int i = 0; i < MAX_VOLUMES; i++) {
        if (strcmp(s_volumes[i].name, volume) == 0) {
            err = MC_ERR_INVALID_STATE;
            break;
        }
    }
    for (int i = 0; err == MC_ERR_FULL && i < MAX_VOLUMES; i++) {
        if (!s_volumes[i].name[0]) {
            snprintf(s_volumes[i].name, VOLUME_MAX, "%s", volume);
            snprintf(s_volumes[i].root, ROOT_MAX, "%s", root);
            err = MC_OK;
        }
    }
    mc_unlock(&s_lock);
    if (err == MC_OK) {
        MC_LOGI(TAG, "/%s -> %s", volume, root);
    }
    return err;
}

void mc_fs_unmount(const char *volume)
{
    mc_lock(&s_lock);
    for (int i = 0; volume && i < MAX_VOLUMES; i++) {
        if (strcmp(s_volumes[i].name, volume) == 0) {
            memset(&s_volumes[i], 0, sizeof(s_volumes[i]));
        }
    }
    mc_unlock(&s_lock);
}

bool mc_fs_mounted(const char *volume)
{
    bool found = false;
    mc_lock(&s_lock);
    for (int i = 0; volume && volume[0] && i < MAX_VOLUMES; i++) {
        found |= strcmp(s_volumes[i].name, volume) == 0;
    }
    mc_unlock(&s_lock);
    return found;
}

/* Native path of an OS path; @p root_len (optional) receives the length of
 * the volume root in it. */
static mc_err_t resolve_root(const char *path, char out[NATIVE_MAX], size_t *root_len)
{
    if (!mc_fs_path_valid(path)) {
        return MC_ERR_INVALID_ARG;
    }
    const char *rest = strchr(path + 1, '/');
    size_t vlen = rest ? (size_t)(rest - path - 1) : strlen(path + 1);
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_lock(&s_lock);
    for (int i = 0; i < MAX_VOLUMES; i++) {
        if (s_volumes[i].name[0] && strlen(s_volumes[i].name) == vlen && memcmp(s_volumes[i].name, path + 1, vlen) == 0) {
            snprintf(out, NATIVE_MAX, "%s%s", s_volumes[i].root, rest ? rest : "");
            if (root_len) {
                *root_len = strlen(s_volumes[i].root);
            }
            err = MC_OK;
            break;
        }
    }
    mc_unlock(&s_lock);
    return err;
}

static mc_err_t resolve(const char *path, char out[NATIVE_MAX])
{
    return resolve_root(path, out, NULL);
}

static mc_err_t from_errno(int e)
{
    switch (e) {
    case ENOENT:
    case ENOTDIR:
        return MC_ERR_NOT_FOUND;
    case EEXIST:
    case ENOTEMPTY:
        return MC_ERR_INVALID_STATE;
    case ENOSPC:
        return MC_ERR_FULL;
    case ENOMEM:
        return MC_ERR_NO_MEM;
    case EACCES:
    case EPERM:
    case EROFS:
        return MC_ERR_DENIED;
    default:
        return MC_ERR_IO;
    }
}

mc_err_t mc_fs_stat(const char *path, mc_fs_stat_t *out)
{
    char native[NATIVE_MAX];
    mc_err_t err = resolve(path, native);
    if (err != MC_OK || !out) {
        return err != MC_OK ? err : MC_ERR_INVALID_ARG;
    }
    struct stat st;
    if (stat(native, &st) != 0) {
        return from_errno(errno);
    }
    out->is_dir = S_ISDIR(st.st_mode);
    out->size = st.st_size > (off_t)UINT32_MAX ? UINT32_MAX : (uint32_t)st.st_size;
    return MC_OK;
}

mc_err_t mc_fs_read_at(const char *path, uint32_t offset, void *buf, size_t size, size_t *got)
{
    char native[NATIVE_MAX];
    mc_err_t err = resolve(path, native);
    if (err != MC_OK) {
        return err;
    }
    if ((!buf && size) || !got) {
        return MC_ERR_INVALID_ARG;
    }
    *got = 0;
    FILE *f = fopen(native, "rb");
    if (!f) {
        return from_errno(errno);
    }
    if (fseek(f, (long)offset, SEEK_SET) != 0) {
        fclose(f);
        return MC_ERR_IO;
    }
    size_t n = size ? fread(buf, 1, size, f) : 0;
    err = ferror(f) ? MC_ERR_IO : MC_OK;
    fclose(f);
    *got = n;
    return err;
}

mc_err_t mc_fs_read_file(const char *path, void *buf, size_t size, size_t *len)
{
    mc_fs_stat_t st;
    mc_err_t err = mc_fs_stat(path, &st);
    if (err != MC_OK) {
        return err;
    }
    if (!len || st.is_dir) {
        return MC_ERR_INVALID_ARG;
    }
    *len = st.size;
    if (st.size > size) {
        return MC_ERR_BUF_TOO_SMALL;
    }
    size_t got = 0;
    err = mc_fs_read_at(path, 0, buf, st.size, &got);
    if (err == MC_OK && got != st.size) {
        err = MC_ERR_IO; /* changed while reading */
    }
    *len = got;
    return err;
}

mc_err_t mc_fs_writer_open(const char *path, mc_fs_writer_t **out)
{
    char native[NATIVE_MAX + 4];
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    *out = NULL;
    mc_err_t err = resolve(path, native);
    if (err != MC_OK) {
        return err;
    }
    if (strlen(path) + 4 >= MC_FS_PATH_MAX) {
        return MC_ERR_INVALID_ARG; /* no room for ".tmp" */
    }
    strcat(native, ".tmp");
    mc_fs_writer_t *w = calloc(1, sizeof(*w));
    if (!w) {
        return MC_ERR_NO_MEM;
    }
    w->f = fopen(native, "wb");
    if (!w->f) {
        err = from_errno(errno);
        free(w);
        return err;
    }
    snprintf(w->path, sizeof(w->path), "%s", path);
    *out = w;
    return MC_OK;
}

mc_err_t mc_fs_writer_append(mc_fs_writer_t *w, const void *data, size_t len)
{
    if (!w || (!data && len)) {
        return MC_ERR_INVALID_ARG;
    }
    if (w->failed) {
        return MC_ERR_IO;
    }
    if (len && fwrite(data, 1, len, w->f) != len) {
        w->failed = true;
        return errno == ENOSPC ? MC_ERR_FULL : MC_ERR_IO;
    }
    return MC_OK;
}

static void tmp_native(const char *path, char out[NATIVE_MAX + 4])
{
    if (resolve(path, out) == MC_OK) {
        strcat(out, ".tmp");
    } else {
        out[0] = '\0';
    }
}

void mc_fs_writer_abort(mc_fs_writer_t *w)
{
    if (!w) {
        return;
    }
    char tmp[NATIVE_MAX + 4];
    fclose(w->f);
    tmp_native(w->path, tmp);
    if (tmp[0]) {
        unlink(tmp);
    }
    free(w);
}

mc_err_t mc_fs_writer_commit(mc_fs_writer_t *w)
{
    if (!w) {
        return MC_ERR_INVALID_ARG;
    }
    char tmp[NATIVE_MAX + 4];
    char native[NATIVE_MAX];
    bool ok = !w->failed && fflush(w->f) == 0;
#ifndef ESP_PLATFORM
    ok = ok && fsync(fileno(w->f)) == 0;
#endif
    ok = fclose(w->f) == 0 && ok;
    tmp_native(w->path, tmp);
    mc_err_t err = ok ? resolve(w->path, native) : MC_ERR_IO;
    if (err == MC_OK && tmp[0]) {
        /* FAT cannot rename over an existing file, so the old one goes first. */
        if (unlink(native) != 0 && errno != ENOENT) {
            err = from_errno(errno);
        } else if (rename(tmp, native) != 0) {
            err = from_errno(errno);
        }
    }
    if (err != MC_OK && tmp[0]) {
        unlink(tmp);
    }
    free(w);
    return err;
}

mc_err_t mc_fs_write_file(const char *path, const void *data, size_t len)
{
    mc_fs_writer_t *w;
    mc_err_t err = mc_fs_writer_open(path, &w);
    if (err != MC_OK) {
        return err;
    }
    err = mc_fs_writer_append(w, data, len);
    if (err != MC_OK) {
        mc_fs_writer_abort(w);
        return err;
    }
    return mc_fs_writer_commit(w);
}

mc_err_t mc_fs_mkdir(const char *path)
{
    char native[NATIVE_MAX];
    size_t root_len = 0;
    mc_err_t err = resolve_root(path, native, &root_len);
    if (err != MC_OK) {
        return err;
    }
    if (!native[root_len]) {
        return MC_OK; /* the volume itself */
    }
    /* Create every level below the volume root. */
    for (char *p = native + root_len + 1;; p++) {
        if (*p == '/' || *p == '\0') {
            char c = *p;
            *p = '\0';
            struct stat st;
            if (mkdir(native, 0755) != 0) {
                int e = errno;
                if (e != EEXIST) {
                    return from_errno(e);
                }
                if (stat(native, &st) != 0 || !S_ISDIR(st.st_mode)) {
                    return MC_ERR_INVALID_STATE; /* a file is in the way */
                }
            }
            *p = c;
            if (!c) {
                break;
            }
        }
    }
    return MC_OK;
}

mc_err_t mc_fs_remove(const char *path)
{
    char native[NATIVE_MAX];
    mc_err_t err = resolve(path, native);
    if (err != MC_OK) {
        return err;
    }
    if (!strchr(path + 1, '/')) {
        return MC_ERR_DENIED; /* the volume itself */
    }
    struct stat st;
    if (stat(native, &st) != 0) {
        return from_errno(errno);
    }
    if ((S_ISDIR(st.st_mode) ? rmdir(native) : unlink(native)) != 0) {
        return from_errno(errno);
    }
    return MC_OK;
}

/* First entry of a directory other than "." and "..", for removing trees. */
static bool first_entry(const char *native, char name[MC_FS_NAME_MAX])
{
    DIR *d = opendir(native);
    if (!d) {
        return false;
    }
    bool found = false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        if (!name_valid(e->d_name, strlen(e->d_name))) {
            continue; /* cannot be addressed; rmdir below will report it */
        }
        memcpy(name, e->d_name, strlen(e->d_name) + 1); /* shorter than MC_FS_NAME_MAX */
        found = true;
        break;
    }
    closedir(d);
    return found;
}

static mc_err_t remove_tree(const char *path, int depth)
{
    mc_fs_stat_t st;
    mc_err_t err = mc_fs_stat(path, &st);
    if (err != MC_OK) {
        return err == MC_ERR_NOT_FOUND ? MC_OK : err;
    }
    if (st.is_dir) {
        if (depth > MC_FS_DEPTH_MAX) {
            return MC_ERR_INVALID_STATE;
        }
        char native[NATIVE_MAX];
        char name[MC_FS_NAME_MAX];
        char child[MC_FS_PATH_MAX];
        resolve(path, native);
        while (first_entry(native, name)) {
            if (snprintf(child, sizeof(child), "%s/%s", path, name) >= (int)sizeof(child)) {
                return MC_ERR_INVALID_STATE;
            }
            err = remove_tree(child, depth + 1);
            if (err != MC_OK) {
                return err;
            }
        }
    }
    return mc_fs_remove(path);
}

mc_err_t mc_fs_remove_tree(const char *path)
{
    return remove_tree(path, 0);
}

mc_err_t mc_fs_rename(const char *from, const char *to)
{
    char a[NATIVE_MAX];
    char b[NATIVE_MAX];
    mc_err_t err = resolve(from, a);
    if (err == MC_OK) {
        err = resolve(to, b);
    }
    if (err != MC_OK) {
        return err;
    }
    const char *va = strchr(from + 1, '/');
    const char *vb = strchr(to + 1, '/');
    if (!va || !vb || va - from != vb - to || memcmp(from, to, (size_t)(va - from)) != 0) {
        return MC_ERR_INVALID_ARG; /* volume itself or another volume */
    }
    struct stat st;
    if (stat(b, &st) == 0) {
        return MC_ERR_INVALID_STATE;
    }
    if (rename(a, b) != 0) {
        return from_errno(errno);
    }
    return MC_OK;
}

mc_err_t mc_fs_list(const char *dir, mc_fs_list_cb_t cb, void *ctx)
{
    char native[NATIVE_MAX];
    mc_err_t err = resolve(dir, native);
    if (err != MC_OK || !cb) {
        return err != MC_OK ? err : MC_ERR_INVALID_ARG;
    }
    DIR *d = opendir(native);
    if (!d) {
        return from_errno(errno);
    }
    size_t base = strlen(native);
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name);
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 || !name_valid(e->d_name, n) ||
            base + 1 + n >= NATIVE_MAX) {
            continue;
        }
        native[base] = '/';
        memcpy(native + base + 1, e->d_name, n + 1);
        struct stat st;
        bool ok = stat(native, &st) == 0;
        native[base] = '\0';
        if (!ok) {
            continue;
        }
        mc_fs_stat_t s = {
            .is_dir = S_ISDIR(st.st_mode),
            .size = st.st_size > (off_t)UINT32_MAX ? UINT32_MAX : (uint32_t)st.st_size,
        };
        if (!cb(ctx, e->d_name, &s)) {
            break;
        }
    }
    closedir(d);
    return MC_OK;
}

typedef struct {
    char (*names)[MC_FS_NAME_MAX];
    uint32_t *sizes;
    size_t count;
} files_t;

static bool collect_file(void *ctx, const char *name, const mc_fs_stat_t *st)
{
    files_t *f = ctx;
    if (!st->is_dir && f->count < MC_FS_SORTED_MAX) {
        memcpy(f->names[f->count], name, strlen(name) + 1);
        f->sizes[f->count++] = st->size;
    }
    return true;
}

mc_err_t mc_fs_file_at(const char *dir, uint32_t index, char name[MC_FS_NAME_MAX], uint32_t *size)
{
    if (!name) {
        return MC_ERR_INVALID_ARG;
    }
    files_t f = {.names = malloc(sizeof(*f.names) * MC_FS_SORTED_MAX),
                 .sizes = malloc(sizeof(uint32_t) * MC_FS_SORTED_MAX)};
    if (!f.names || !f.sizes) {
        free(f.names);
        free(f.sizes);
        return MC_ERR_NO_MEM;
    }
    mc_err_t err = mc_fs_list(dir, collect_file, &f);
    if (err == MC_OK) {
        /* index-th smallest name, without sorting the whole list */
        err = MC_ERR_NOT_FOUND;
        for (size_t i = 0; i < f.count; i++) {
            uint32_t smaller = 0;
            for (size_t j = 0; j < f.count; j++) {
                smaller += strcmp(f.names[j], f.names[i]) < 0;
            }
            if (smaller == index) {
                memcpy(name, f.names[i], strlen(f.names[i]) + 1);
                if (size) {
                    *size = f.sizes[i];
                }
                err = MC_OK;
                break;
            }
        }
    }
    free(f.names);
    free(f.sizes);
    return err;
}
