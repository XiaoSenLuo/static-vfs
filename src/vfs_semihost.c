/*
 * SPDX-FileCopyrightText: 2020-2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/vfs_semihost.c:
 * - esp_cpu_dbgr_is_attached() replaced by the os-hook debugger_attached()
 * - esp_log replaced by VFS_LOGx (os hooks)
 * - heap-allocated vfs_semihost_dir_t replaced by a static pool
 */

#include <stdarg.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#include "vfs/vfs.h"
#include "vfs_os_priv.h"
#include "vfs_pool.h"
#include "semihost_call.h"
#include "vfs/vfs_semihost.h"
#include "vfs/vfs_ops.h"

#ifndef VFS_SEMIHOSTFS_MAX_MOUNT_POINTS
#define VFS_SEMIHOSTFS_MAX_MOUNT_POINTS 1
#endif

#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif

static const char *TAG = "esp_semihost";

#ifdef VFS_SUPPORT_DIR
typedef struct {
    char path[256];         /*!< VFS DIR stream path */
    struct dirent e;        /*!< Last open dirent */
    long id;                /*!< DIR* unique id */
} vfs_semihost_dir_t;

/* Directory stream objects come from a static pool instead of calloc/free. */
typedef struct {
    bool used;
    vfs_semihost_dir_t dir;
} vfs_semihost_dir_slot_t;

VFS_POOL_DECLARE(s_semihost_dir, vfs_semihost_dir_slot_t, VFS_SEMIHOSTFS_MAX_DIRS)
#endif

/* Additional open flags */

/* There is no O_BINARY flag defined in newlib, as well as on Linux,
 * but we are leaving it to have the flags table identical to OpenOCD.
 * (Some host libcs, e.g. MinGW, do define it.)
 */
#ifndef O_BINARY
#define O_BINARY 0
#endif

/* The table is identical to the one in OpenOCD semihosting_common.c */
static const int open_modeflags[12] = {
    O_RDONLY,
    O_RDONLY | O_BINARY,
    O_RDWR,
    O_RDWR   | O_BINARY,
    O_WRONLY | O_CREAT | O_TRUNC,
    O_WRONLY | O_CREAT | O_TRUNC  | O_BINARY,
    O_RDWR   | O_CREAT | O_TRUNC,
    O_RDWR   | O_CREAT | O_TRUNC  | O_BINARY,
    O_WRONLY | O_CREAT | O_APPEND,
    O_WRONLY | O_CREAT | O_APPEND | O_BINARY,
    O_RDWR   | O_CREAT | O_APPEND,
    O_RDWR   | O_CREAT | O_APPEND | O_BINARY
};

/**
 * @brief Get the number of appropriate file open mode set from open_modeflags and add some esp flags to them
 *
 * @param flags value, every bit of which reflects state of some open-file flag
 * @return index of the flag from @ref open_modeflags[], or -1 if invalid flags combination is given.
 */
static inline int get_o_mode(int flags) {
    if (flags & O_EXCL) { // bypassing lacking of this at table above
        flags &= ~(O_EXCL);
        flags |= O_CREAT;
    }

    for (int i = 0; i < (int)(sizeof(open_modeflags) / sizeof(open_modeflags[0])); i++) {
        if (flags == open_modeflags[i]) {
            return i;
        }
    }
    return -1; // there is no corresponding mode in the table
}

typedef struct {
    char base_path[VFS_PATH_MAX + 1];                    /* base path in VFS where host semihosting dir is mounted */
} vfs_semihost_ctx_t;

static vfs_semihost_ctx_t s_semhost_ctx[VFS_SEMIHOSTFS_MAX_MOUNT_POINTS];

static inline bool ctx_is_unused(const vfs_semihost_ctx_t* ctx)
{
    return ctx->base_path[0] == 0;
}

#define FAIL_IF_NO_DEBUGGER() \
    do { \
        if (!vfs_os_debugger_attached()) { \
            errno = EIO; \
            return -1; \
        } \
    } while(0)

static vfs_err_t vfs_semihost_drvinfo(vfs_semihost_ctx_t *ctx)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    int ret = semihosting_ver_info();
    if (ret == -1) {
        /* Unsupported syscall - old version of OpenOCD */
        return VFS_ERR_INVALID_VERSION;
    }
    return VFS_OK;
}

static int vfs_semihost_open(void* ctx, const char* path, int flags, int mode)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s 0x%x 0x%x'", __func__, path, flags, mode);
    int o_mode = get_o_mode(flags);
    if (o_mode == -1) { /* if wrong flags - error */
        errno = EINVAL;
        return -1;
    }
    return semihosting_open(path, o_mode, mode);
}

static ssize_t vfs_semihost_write(void* ctx, int fd, const void * data, size_t size)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (data == NULL) {
        errno = EINVAL;
        return -1;
    }

    VFS_LOGV(TAG, "%s: %d %u bytes", __func__, fd, size);
    return semihosting_write(fd, data, size);
}

static ssize_t vfs_semihost_read(void* ctx, int fd, void* data, size_t size)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (data == NULL) {
        errno = EINVAL;
        return -1;
    }

    VFS_LOGV(TAG, "%s: %d %u bytes", __func__, fd, size);
    return semihosting_read(fd, data, size);
}

static int vfs_semihost_close(void* ctx, int fd)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    VFS_LOGV(TAG, "%s: %d", __func__, fd);
    return semihosting_close(fd);
}

static off_t vfs_semihost_lseek(void* ctx, int fd, off_t offset, int mode)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    return semihosting_seek(fd, offset, mode);
}

static int vfs_semihost_fstat(void* ctx, int fd, struct stat *statbuf)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (statbuf == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '0x%x'", __func__, fd);
    return semihosting_fstat(fd, statbuf);
}

static int vfs_semihost_fsync(void* ctx, int fd)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    VFS_LOGV(TAG, "%s: '0x%x'", __func__, fd);
    return semihosting_fsync(fd);
}

#ifdef VFS_SUPPORT_DIR
static int vfs_semihost_mkdir(void* ctx, const char* path, mode_t mode)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s 0x%x'", __func__, path, (unsigned) mode);
    return semihosting_mkdir(path, mode);
}

static int vfs_semihost_rmdir(void* ctx, const char* path)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s'", __func__, path);
    return semihosting_rmdir(path);
}

static int vfs_semihost_access(void* ctx, const char* path, int mode)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s 0x%x'", __func__, path, mode);
    return semihosting_access(path, mode);
}

static int vfs_semihost_truncate(void* ctx, const char* path, off_t length)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (length < 0) {
        errno = EINVAL;
        return -1;
    }

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s after %ld bytes'", __func__, path, (long) length);
    return semihosting_truncate(path, length);
}

static int vfs_semihost_utime(void* ctx, const char* path, const struct utimbuf *times)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path == NULL || times == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s'", __func__, path);
    return semihosting_utime(path, times);
}

static int vfs_semihost_stat(void* ctx, const char *path, struct stat *statbuf)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (statbuf == NULL || path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s'", __func__, path);
    return semihosting_stat(path, statbuf);
}

static int vfs_semihost_rename(void* ctx, const char *old_name, const char *new_name)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (old_name == NULL || new_name == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s -> %s'", __func__, old_name, new_name);
    return semihosting_rename(old_name, new_name);
}

static int vfs_semihost_link(void* ctx, const char *path1, const char *path2)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path1 == NULL || path2 == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s <-> %s'", __func__, path1, path2);
    return semihosting_link(path1, path2);
}

static int vfs_semihost_unlink(void* ctx, const char *path)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: '%s'", __func__, path);
    return semihosting_unlink(path);
}

static void* vfs_semihost_opendir(void* ctx, const char *path)
{
    (void) ctx;
    if (!vfs_os_debugger_attached()) {
        return NULL;
    }

    if (path == NULL) {
        errno = ENOENT;
        return NULL;
    }

    vfs_semihost_dir_slot_t *slot = s_semihost_dir_alloc();
    if (slot == NULL) {
        VFS_LOGE(TAG, "Error on vfs_semihost_dir_t creation");
        errno = ENOMEM;
        return NULL;
    }
    vfs_semihost_dir_t *semihost_dirp = &slot->dir;
    memset(semihost_dirp, 0, sizeof(*semihost_dirp));

    strncpy(semihost_dirp->path, path, sizeof(semihost_dirp->path) - 1);
    VFS_LOGV(TAG, "%s: '%s'", __func__, path);
    int ret_fd = semihosting_opendir(path, &semihost_dirp->id);
    if (ret_fd < 0) {
        s_semihost_dir_free(slot);
        return NULL;
    }
    return semihost_dirp;
}

static int vfs_semihost_closedir(void* ctx, void* dirp)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    vfs_semihost_dir_t *semihost_dirp = (vfs_semihost_dir_t*)dirp;
    if (semihost_dirp == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: %s %ld", __func__, semihost_dirp->path, semihost_dirp->id);
    int ret_fd = semihosting_closedir(semihost_dirp->id);
    s_semihost_dir_free((vfs_semihost_dir_slot_t *) semihost_dirp);
    return ret_fd;
}

static long vfs_semihost_telldir(void* ctx, void* dirp)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    vfs_semihost_dir_t *semihost_dirp = (vfs_semihost_dir_t*)dirp;
    if (semihost_dirp == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: %s %ld", __func__, semihost_dirp->path, semihost_dirp->id);
    return semihosting_telldir(semihost_dirp->id);
}

static int vfs_semihost_readdir_r(void* ctx, void* dirp, struct dirent* entry, struct dirent** out_dirent)
{
    (void) ctx;
    FAIL_IF_NO_DEBUGGER();

    vfs_semihost_dir_t *semihost_dirp = (vfs_semihost_dir_t *)dirp;
    if (semihost_dirp == NULL || entry == NULL || out_dirent == NULL) {
        errno = ENOENT;
        return -1;
    }

    VFS_LOGV(TAG, "%s: %s %ld", __func__, semihost_dirp->path, semihost_dirp->id);
    int ret_fd = semihosting_readdir((long)(intptr_t)entry, semihost_dirp->id);
    if (ret_fd < 0) {
        if (errno == 0) { /* end of directory */
            *out_dirent = NULL;
            return 0;
        }
        return errno;
    }
    *out_dirent = entry;
    return 0;
}

static struct dirent* vfs_semihost_readdir(void* ctx, void* dirp)
{
    if (!vfs_os_debugger_attached()) {
        return NULL;
    }

    vfs_semihost_dir_t *semihost_dirp = (vfs_semihost_dir_t *)dirp;
    struct dirent *dir_ptr;
    VFS_LOGV(TAG, "%s: %s %ld", __func__, semihost_dirp->path, semihost_dirp->id);
    int ret = vfs_semihost_readdir_r(ctx, (void*)semihost_dirp, &semihost_dirp->e, &dir_ptr);
    if (ret != 0) {
        errno = ret;
        return NULL;
    }
    return dir_ptr;
}

static void vfs_semihost_seekdir(void* ctx, void* pdir, long offset)
{
    (void) ctx;
    if (!vfs_os_debugger_attached()) {
        return;
    }

    vfs_semihost_dir_t *semihost_dirp = (vfs_semihost_dir_t *) pdir;
    if (semihost_dirp != NULL) {
        VFS_LOGV(TAG, "%s: %s %ld '%ld' bytes", __func__, semihost_dirp->path, semihost_dirp->id, offset);
        semihosting_seekdir(semihost_dirp->id, offset);
    }
}
#endif // VFS_SUPPORT_DIR

#ifdef VFS_SUPPORT_DIR
static const vfs_dir_ops_t s_vfs_semihost_dir = {
    .mkdir_p = &vfs_semihost_mkdir,
    .rmdir_p = &vfs_semihost_rmdir,
    .access_p = &vfs_semihost_access,
    .truncate_p = &vfs_semihost_truncate,
    .utime_p = &vfs_semihost_utime,
    .stat_p = &vfs_semihost_stat,
    .rename_p = &vfs_semihost_rename,
    .link_p = &vfs_semihost_link,
    .unlink_p = &vfs_semihost_unlink,
    .opendir_p = &vfs_semihost_opendir,
    .closedir_p = &vfs_semihost_closedir,
    .telldir_p = &vfs_semihost_telldir,
    .readdir_p = &vfs_semihost_readdir,
    .readdir_r_p = &vfs_semihost_readdir_r,
    .seekdir_p = &vfs_semihost_seekdir,
};
#endif // VFS_SUPPORT_DIR

static const vfs_fs_ops_t s_vfs_semihost = {
    .write_p = &vfs_semihost_write,
    .open_p = &vfs_semihost_open,
    .close_p = &vfs_semihost_close,
    .read_p = &vfs_semihost_read,
    .lseek_p = &vfs_semihost_lseek,
    .fsync_p = &vfs_semihost_fsync,
    .fstat_p = &vfs_semihost_fstat,
#ifdef VFS_SUPPORT_DIR
    .dir = &s_vfs_semihost_dir,
#endif // VFS_SUPPORT_DIR
};

vfs_err_t vfs_semihost_register(const char* base_path)
{
    assert(base_path);

    VFS_LOGD(TAG, "Register semihosting driver '%s'", base_path);
    if (!vfs_os_debugger_attached()) {
        VFS_LOGE(TAG, "OpenOCD is not connected!");
        return VFS_ERR_NOT_SUPPORTED;
    }
    int i = 0;
    for (i = 0; i < VFS_SEMIHOSTFS_MAX_MOUNT_POINTS; i++) {
        if (ctx_is_unused(&s_semhost_ctx[i])) {
            break;
        }
        if (strcmp(base_path, s_semhost_ctx[i].base_path) == 0) {
            return VFS_ERR_INVALID_STATE;
        }
    }
    if (i == VFS_SEMIHOSTFS_MAX_MOUNT_POINTS) {
        return VFS_ERR_NO_MEM;
    }
    strncpy(s_semhost_ctx[i].base_path, base_path, sizeof(s_semhost_ctx[i].base_path) - 1);
    s_semhost_ctx[i].base_path[sizeof(s_semhost_ctx[i].base_path) - 1] = 0;

    VFS_LOGD(TAG, "Register semihosting driver %d %p", i, (void *) &s_semhost_ctx[i]);

    vfs_err_t err;
    /* Check for older OpenOCD versions */
    err = vfs_semihost_drvinfo(&s_semhost_ctx[i]); // define semihosting version
    if (err != VFS_OK) {
        VFS_LOGE(TAG, "Incompatible OpenOCD version detected. Please follow the getting started guides to install the required version.");
    }

    err = vfs_register_fs(base_path, &s_vfs_semihost, VFS_FLAG_STATIC | VFS_FLAG_CONTEXT_PTR, &s_semhost_ctx[i]);
    if (err != VFS_OK) {
        VFS_LOGE(TAG, "Can't register the semihosting! Error: %s", vfs_err_to_name(err));
        return err;
    }
    return err;
}

vfs_err_t vfs_semihost_unregister(const char* base_path)
{
    assert(base_path);

    VFS_LOGD(TAG, "Unregister semihosting driver @ '%s'", base_path);
    int i = 0;
    for (i = 0; i < VFS_SEMIHOSTFS_MAX_MOUNT_POINTS; i++) {
        if (s_semhost_ctx[i].base_path[0] != 0 && strcmp(base_path, s_semhost_ctx[i].base_path) == 0) {
            break;
        }
    }
    if (i == VFS_SEMIHOSTFS_MAX_MOUNT_POINTS) {
        return VFS_ERR_INVALID_ARG;
    }
    vfs_err_t ret = vfs_unregister(s_semhost_ctx[i].base_path);
    if (ret != VFS_OK) {
        return ret;
    }
    s_semhost_ctx[i].base_path[0] = 0;
    VFS_LOGD(TAG, "Unregistered semihosting driver @ '%s'", base_path);
    return VFS_OK;
}
