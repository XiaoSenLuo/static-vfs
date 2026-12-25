/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "test_drv.h"
#include "vfs_os_priv.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>

static testfs_ctx_t *g_default_ctx;

void testfs_set_default_ctx(testfs_ctx_t *ctx)
{
    g_default_ctx = ctx;
}

void testfs_init_ctx(testfs_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->max_fds = TESTFS_MAX_LOCAL_FDS;
}

void test_teardown_unregister_all(void)
{
    for (int i = VFS_MAX_COUNT - 1; i >= 0; --i) {
        vfs_unregister_with_id(i);
    }
}

/* ------------------------------------------------------------------ */
/* Context-flavor implementations (first arg is the driver context)   */
/* ------------------------------------------------------------------ */

static int testfs_open_impl(testfs_ctx_t *ctx, const char *path, int flags, int mode)
{
    (void) mode;
    ctx->open_calls++;
    if (ctx->open_fail) {
        errno = ENOENT;
        return -1;
    }
    strncpy(ctx->last_path, path, sizeof(ctx->last_path) - 1);
    ctx->last_path[sizeof(ctx->last_path) - 1] = 0;
    int max = ctx->max_fds ? ctx->max_fds : TESTFS_MAX_LOCAL_FDS;
    if (max > TESTFS_MAX_LOCAL_FDS) {
        max = TESTFS_MAX_LOCAL_FDS;
    }
    for (int i = 0; i < max; i++) {
        if (!ctx->fd_in_use[i]) {
            ctx->fd_in_use[i] = true;
            return i;
        }
    }
    errno = ENOMEM;
    return -1;
}

static int testfs_close_impl(testfs_ctx_t *ctx, int fd)
{
    ctx->close_calls++;
    /* fds assigned via fd_range/register_fd were never opened through
     * open(), so don't require fd_in_use here. */
    if (fd < 0 || fd >= TESTFS_MAX_LOCAL_FDS) {
        errno = EBADF;
        return -1;
    }
    ctx->fd_in_use[fd] = false;
    return 0;
}

static ssize_t testfs_read_impl(testfs_ctx_t *ctx, int fd, void *dst, size_t size)
{
    (void) fd;
    ctx->read_calls++;
    char *out = (char *) dst;
    for (size_t i = 0; i < size; i++) {
        out[i] = (char) ('A' + (i % 26));
    }
    return (ssize_t) size;
}

static ssize_t testfs_write_impl(testfs_ctx_t *ctx, int fd, const void *data, size_t size)
{
    (void) fd;
    (void) data;
    ctx->write_calls++;
    return (ssize_t) size;
}

static off_t testfs_lseek_impl(testfs_ctx_t *ctx, int fd, off_t offset, int whence)
{
    (void) fd;
    (void) whence;
    ctx->lseek_calls++;
    return offset;
}

static int testfs_fstat_impl(testfs_ctx_t *ctx, int fd, struct stat *st)
{
    (void) fd;
    ctx->fstat_calls++;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0666;
    st->st_size = 1234;
    return 0;
}

static int testfs_fcntl_impl(testfs_ctx_t *ctx, int fd, int cmd, int arg)
{
    (void) fd;
    (void) cmd;
    (void) arg;
    ctx->fcntl_calls++;
    return 0;
}

static int testfs_ioctl_impl(testfs_ctx_t *ctx, int fd, int cmd, va_list args)
{
    (void) fd;
    (void) args;
    ctx->ioctl_calls++;
    return cmd;
}

static int testfs_fsync_impl(testfs_ctx_t *ctx, int fd)
{
    (void) fd;
    ctx->fsync_calls++;
    return 0;
}

static ssize_t testfs_pread_impl(testfs_ctx_t *ctx, int fd, void *dst, size_t size, off_t offset)
{
    (void) fd;
    (void) dst;
    (void) offset;
    ctx->pread_calls++;
    return (ssize_t) size;
}

static ssize_t testfs_pwrite_impl(testfs_ctx_t *ctx, int fd, const void *src, size_t size, off_t offset)
{
    (void) fd;
    (void) src;
    (void) offset;
    ctx->pwrite_calls++;
    return (ssize_t) size;
}

#if VFS_SUPPORT_DIR
static int testfs_stat_impl(testfs_ctx_t *ctx, const char *path, struct stat *st)
{
    ctx->stat_calls++;
    strncpy(ctx->last_arg_path, path, sizeof(ctx->last_arg_path) - 1);
    ctx->last_arg_path[sizeof(ctx->last_arg_path) - 1] = 0;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0666;
    st->st_size = 4321;
    return 0;
}

static int testfs_mkdir_impl(testfs_ctx_t *ctx, const char *name, mode_t mode)
{
    (void) mode;
    ctx->mkdir_calls++;
    strncpy(ctx->last_arg_path, name, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static int testfs_rmdir_impl(testfs_ctx_t *ctx, const char *name)
{
    ctx->rmdir_calls++;
    strncpy(ctx->last_arg_path, name, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static int testfs_unlink_impl(testfs_ctx_t *ctx, const char *path)
{
    ctx->unlink_calls++;
    strncpy(ctx->last_arg_path, path, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static int testfs_rename_impl(testfs_ctx_t *ctx, const char *src, const char *dst)
{
    ctx->rename_calls++;
    strncpy(ctx->last_arg_path, src, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static int testfs_access_impl(testfs_ctx_t *ctx, const char *path, int amode)
{
    (void) amode;
    ctx->access_calls++;
    strncpy(ctx->last_arg_path, path, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static int testfs_truncate_impl(testfs_ctx_t *ctx, const char *path, off_t length)
{
    (void) length;
    ctx->truncate_calls++;
    strncpy(ctx->last_arg_path, path, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static int testfs_utime_impl(testfs_ctx_t *ctx, const char *path, const struct utimbuf *times)
{
    (void) times;
    ctx->utime_calls++;
    strncpy(ctx->last_arg_path, path, sizeof(ctx->last_arg_path) - 1);
    return 0;
}

static void *testfs_opendir_impl(testfs_ctx_t *ctx, const char *name)
{
    ctx->opendir_calls++;
    strncpy(ctx->last_arg_path, name, sizeof(ctx->last_arg_path) - 1);
    ctx->dir_pos = 0;
    return ctx; /* opaque driver handle */
}

static const char *dir_entries[TESTFS_MAX_DIR_ENTRIES] = { "alpha", "beta", "gamma", "delta" };

static struct dirent *testfs_readdir_impl(testfs_ctx_t *ctx, void *drv_dir)
{
    (void) drv_dir;
    ctx->readdir_calls++;
    if (ctx->dir_pos >= TESTFS_MAX_DIR_ENTRIES) {
        return NULL;
    }
    memset(&ctx->dirent, 0, sizeof(ctx->dirent));
    strncpy(ctx->dirent.d_name, dir_entries[ctx->dir_pos], sizeof(ctx->dirent.d_name) - 1);
    ctx->dir_pos++;
    return &ctx->dirent;
}

static int testfs_readdir_r_impl(testfs_ctx_t *ctx, void *drv_dir, struct dirent *entry, struct dirent **out)
{
    (void) drv_dir;
    ctx->readdir_r_calls++;
    if (ctx->dir_pos >= TESTFS_MAX_DIR_ENTRIES) {
        *out = NULL;
        return 0;
    }
    memset(entry, 0, sizeof(*entry));
    strncpy(entry->d_name, dir_entries[ctx->dir_pos], sizeof(entry->d_name) - 1);
    ctx->dir_pos++;
    *out = entry;
    return 0;
}

static long testfs_telldir_impl(testfs_ctx_t *ctx, void *drv_dir)
{
    (void) drv_dir;
    ctx->telldir_calls++;
    return ctx->dir_pos;
}

static void testfs_seekdir_impl(testfs_ctx_t *ctx, void *drv_dir, long offset)
{
    (void) drv_dir;
    ctx->seekdir_calls++;
    ctx->dir_pos = (int) offset;
}

static int testfs_closedir_impl(testfs_ctx_t *ctx, void *drv_dir)
{
    (void) drv_dir;
    ctx->closedir_calls++;
    return 0;
}

static const vfs_dir_ops_t s_testfs_dir = {
    .stat_p = (vfs_stat_ctx_op_t) testfs_stat_impl,
    .mkdir_p = (vfs_mkdir_ctx_op_t) testfs_mkdir_impl,
    .rmdir_p = (vfs_rmdir_ctx_op_t) testfs_rmdir_impl,
    .unlink_p = (vfs_unlink_ctx_op_t) testfs_unlink_impl,
    .rename_p = (vfs_rename_ctx_op_t) testfs_rename_impl,
    .access_p = (vfs_access_ctx_op_t) testfs_access_impl,
    .truncate_p = (vfs_truncate_ctx_op_t) testfs_truncate_impl,
    .utime_p = (vfs_utime_ctx_op_t) testfs_utime_impl,
    .opendir_p = (vfs_opendir_ctx_op_t) testfs_opendir_impl,
    .readdir_p = (vfs_readdir_ctx_op_t) testfs_readdir_impl,
    .readdir_r_p = (vfs_readdir_r_ctx_op_t) testfs_readdir_r_impl,
    .telldir_p = (vfs_telldir_ctx_op_t) testfs_telldir_impl,
    .seekdir_p = (vfs_seekdir_ctx_op_t) testfs_seekdir_impl,
    .closedir_p = (vfs_closedir_ctx_op_t) testfs_closedir_impl,
};

/* Plain-flavor dir ops: no context argument. */
static int testfs_stat_plain(const char *path, struct stat *st)
{
    return testfs_stat_impl(g_default_ctx, path, st);
}
static int testfs_mkdir_plain(const char *name, mode_t mode)
{
    return testfs_mkdir_impl(g_default_ctx, name, mode);
}
static int testfs_rmdir_plain(const char *name)
{
    return testfs_rmdir_impl(g_default_ctx, name);
}
static int testfs_unlink_plain(const char *path)
{
    return testfs_unlink_impl(g_default_ctx, path);
}
static int testfs_rename_plain(const char *src, const char *dst)
{
    return testfs_rename_impl(g_default_ctx, src, dst);
}
static int testfs_access_plain(const char *path, int amode)
{
    return testfs_access_impl(g_default_ctx, path, amode);
}
static int testfs_truncate_plain(const char *path, off_t length)
{
    return testfs_truncate_impl(g_default_ctx, path, length);
}
static int testfs_utime_plain(const char *path, const struct utimbuf *times)
{
    return testfs_utime_impl(g_default_ctx, path, times);
}
static void *testfs_opendir_plain(const char *name)
{
    return testfs_opendir_impl(g_default_ctx, name);
}
static struct dirent *testfs_readdir_plain(void *drv_dir)
{
    return testfs_readdir_impl(g_default_ctx, drv_dir);
}
static int testfs_readdir_r_plain(void *drv_dir, struct dirent *entry, struct dirent **out)
{
    return testfs_readdir_r_impl(g_default_ctx, drv_dir, entry, out);
}
static long testfs_telldir_plain(void *drv_dir)
{
    return testfs_telldir_impl(g_default_ctx, drv_dir);
}
static void testfs_seekdir_plain(void *drv_dir, long offset)
{
    testfs_seekdir_impl(g_default_ctx, drv_dir, offset);
}
static int testfs_closedir_plain(void *drv_dir)
{
    return testfs_closedir_impl(g_default_ctx, drv_dir);
}

static const vfs_dir_ops_t s_testfs_dir_plain = {
    .stat = testfs_stat_plain,
    .mkdir = testfs_mkdir_plain,
    .rmdir = testfs_rmdir_plain,
    .unlink = testfs_unlink_plain,
    .rename = testfs_rename_plain,
    .access = testfs_access_plain,
    .truncate = testfs_truncate_plain,
    .utime = testfs_utime_plain,
    .opendir = testfs_opendir_plain,
    .readdir = testfs_readdir_plain,
    .readdir_r = testfs_readdir_r_plain,
    .telldir = testfs_telldir_plain,
    .seekdir = testfs_seekdir_plain,
    .closedir = testfs_closedir_plain,
};
#endif // VFS_SUPPORT_DIR

#if VFS_SUPPORT_SELECT
/* Select ops always run on the module-global default context (select tests
 * register their driver in plain flavor). */
static vfs_err_t testfs_start_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
                                     vfs_select_sem_t sem, void **end_select_args)
{
    testfs_ctx_t *ctx = g_default_ctx;
    ctx->start_select_calls++;
    ctx->last_select_sem = sem;
    ctx->sel_read = readfds;
    ctx->sel_write = writefds;
    ctx->sel_error = exceptfds;
    ctx->sel_fd_count = nfds;
    *end_select_args = ctx;
    if (ctx->fail_start_select) {
        return ctx->start_select_err ? ctx->start_select_err : VFS_FAIL;
    }
    /* Clear the watched local fds like real drivers do: only end_select
     * re-adds fds that actually became ready. */
    for (int fd = 0; fd < nfds && fd < TESTFS_MAX_LOCAL_FDS; fd++) {
        if (readfds) {
            FD_CLR(fd, readfds);
        }
        if (writefds) {
            FD_CLR(fd, writefds);
        }
        if (exceptfds) {
            FD_CLR(fd, exceptfds);
        }
    }
    return VFS_OK;
}

static vfs_err_t testfs_end_select(void *end_select_args)
{
    testfs_ctx_t *ctx = (testfs_ctx_t *) end_select_args;
    ctx->end_select_calls++;
    if (ctx->fail_end_select) {
        return VFS_FAIL;
    }
    if (ctx->select_ready && ctx->sel_read) {
        for (int fd = 0; fd < TESTFS_MAX_LOCAL_FDS; ++fd) {
            if (ctx->fd_in_use[fd]) {
                FD_SET(fd, ctx->sel_read);
            }
        }
    }
    return VFS_OK;
}

static int testfs_socket_select_impl(int nfds, fd_set *readfds, fd_set *writefds,
                                     fd_set *errorfds, struct timeval *timeout)
{
    testfs_ctx_t *ctx = g_default_ctx;
    (void) nfds;
    (void) readfds;
    (void) writefds;
    (void) errorfds;
    ctx->socket_select_calls++;
    const vfs_os_hook_t *h = g_vfs_os;
    uint32_t ms = VFS_OS_WAIT_FOREVER;
    if (timeout) {
        ms = (uint32_t) ((uint64_t) timeout->tv_sec * 1000u + ((uint64_t) timeout->tv_usec + 999u) / 1000u);
    }
    if (h && h->sem_take && ctx->socket_sem) {
        h->sem_take(ctx->socket_sem, ms);
    }
    return 0;
}

static void testfs_stop_socket_select(void *sem)
{
    testfs_ctx_t *ctx = g_default_ctx;
    (void) sem;
    ctx->stop_socket_select_calls++;
    const vfs_os_hook_t *h = g_vfs_os;
    if (h && h->sem_give && ctx->socket_sem) {
        h->sem_give(ctx->socket_sem);
    }
}

static void testfs_stop_socket_select_isr(void *sem, bool *woken)
{
    (void) woken;
    testfs_stop_socket_select(sem);
}

static void *testfs_get_socket_select_semaphore(void)
{
    testfs_ctx_t *ctx = g_default_ctx;
    ctx->get_socket_sem_calls++;
    if (ctx->socket_sem == NULL && g_vfs_os && g_vfs_os->sem_create) {
        ctx->socket_sem = g_vfs_os->sem_create();
    }
    return ctx->socket_sem;
}

static const vfs_select_ops_t s_testfs_select = {
    .start_select = testfs_start_select,
    .end_select = testfs_end_select,
    .socket_select = testfs_socket_select_impl,
    .stop_socket_select = testfs_stop_socket_select,
    .stop_socket_select_isr = testfs_stop_socket_select_isr,
    .get_socket_select_semaphore = testfs_get_socket_select_semaphore,
};
#endif // VFS_SUPPORT_SELECT

const vfs_select_ops_t *testfs_get_select_ops(void)
{
#if VFS_SUPPORT_SELECT
    return &s_testfs_select;
#else
    return NULL;
#endif
}

void testfs_trigger_select(testfs_ctx_t *ctx)
{
#if VFS_SUPPORT_SELECT
    if (g_vfs_os && g_vfs_os->sem_give) {
        g_vfs_os->sem_give(ctx->last_select_sem.sem);
    }
#endif
}

/* Plain-flavor fs ops wrappers */
static int testfs_open_plain(const char *path, int flags, int mode)
{
    return testfs_open_impl(g_default_ctx, path, flags, mode);
}
static int testfs_close_plain(int fd)
{
    return testfs_close_impl(g_default_ctx, fd);
}
static ssize_t testfs_read_plain(int fd, void *dst, size_t size)
{
    return testfs_read_impl(g_default_ctx, fd, dst, size);
}
static ssize_t testfs_write_plain(int fd, const void *data, size_t size)
{
    return testfs_write_impl(g_default_ctx, fd, data, size);
}
static off_t testfs_lseek_plain(int fd, off_t offset, int whence)
{
    return testfs_lseek_impl(g_default_ctx, fd, offset, whence);
}
static int testfs_fstat_plain(int fd, struct stat *st)
{
    return testfs_fstat_impl(g_default_ctx, fd, st);
}
static int testfs_fcntl_plain(int fd, int cmd, int arg)
{
    return testfs_fcntl_impl(g_default_ctx, fd, cmd, arg);
}
static int testfs_ioctl_plain(int fd, int cmd, va_list args)
{
    return testfs_ioctl_impl(g_default_ctx, fd, cmd, args);
}
static int testfs_fsync_plain(int fd)
{
    return testfs_fsync_impl(g_default_ctx, fd);
}
static ssize_t testfs_pread_plain(int fd, void *dst, size_t size, off_t offset)
{
    return testfs_pread_impl(g_default_ctx, fd, dst, size, offset);
}
static ssize_t testfs_pwrite_plain(int fd, const void *src, size_t size, off_t offset)
{
    return testfs_pwrite_impl(g_default_ctx, fd, src, size, offset);
}

static vfs_fs_ops_t s_testfs_ops_ctx;
static vfs_fs_ops_t s_testfs_ops_plain;

void testfs_prepare_ops(bool use_context)
{
    /* vfs_fs_ops_t has const-qualified members: build a temporary and
     * memcpy it into place, like the library core does. */
    static vfs_fs_ops_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    if (use_context) {
        const vfs_fs_ops_t t = {
            .open_p = (vfs_open_ctx_op_t) testfs_open_impl,
            .close_p = (vfs_close_ctx_op_t) testfs_close_impl,
            .read_p = (vfs_read_ctx_op_t) testfs_read_impl,
            .write_p = (vfs_write_ctx_op_t) testfs_write_impl,
            .lseek_p = (vfs_lseek_ctx_op_t) testfs_lseek_impl,
            .fstat_p = (vfs_fstat_ctx_op_t) testfs_fstat_impl,
            .fcntl_p = (vfs_fcntl_ctx_op_t) testfs_fcntl_impl,
            .ioctl_p = (vfs_ioctl_ctx_op_t) testfs_ioctl_impl,
            .fsync_p = (vfs_fsync_ctx_op_t) testfs_fsync_impl,
            .pread_p = (vfs_pread_ctx_op_t) testfs_pread_impl,
            .pwrite_p = (vfs_pwrite_ctx_op_t) testfs_pwrite_impl,
#if VFS_SUPPORT_DIR
            .dir = &s_testfs_dir,
#endif
        };
        memcpy(&tmp, &t, sizeof(tmp));
    } else {
        const vfs_fs_ops_t t = {
            .open = (vfs_open_op_t) testfs_open_plain,
            .close = (vfs_close_op_t) testfs_close_plain,
            .read = (vfs_read_op_t) testfs_read_plain,
            .write = (vfs_write_op_t) testfs_write_plain,
            .lseek = (vfs_lseek_op_t) testfs_lseek_plain,
            .fstat = (vfs_fstat_op_t) testfs_fstat_plain,
            .fcntl = (vfs_fcntl_op_t) testfs_fcntl_plain,
            .ioctl = (vfs_ioctl_op_t) testfs_ioctl_plain,
            .fsync = (vfs_fsync_op_t) testfs_fsync_plain,
            .pread = (vfs_pread_op_t) testfs_pread_plain,
            .pwrite = (vfs_pwrite_op_t) testfs_pwrite_plain,
#if VFS_SUPPORT_DIR
            .dir = &s_testfs_dir_plain,
#endif
        };
        memcpy(&tmp, &t, sizeof(tmp));
    }
    memcpy(use_context ? &s_testfs_ops_ctx : &s_testfs_ops_plain, &tmp, sizeof(tmp));
}

const vfs_fs_ops_t *testfs_get_ops(bool use_context)
{
    testfs_prepare_ops(use_context);
    return use_context ? &s_testfs_ops_ctx : &s_testfs_ops_plain;
}

void testfs_make_flat_ops(vfs_ops_t *out, testfs_ctx_t *ctx, bool use_context, bool with_select)
{
    (void) ctx;
    memset(out, 0, sizeof(*out));
    testfs_prepare_ops(use_context);
    const vfs_fs_ops_t *fs = use_context ? &s_testfs_ops_ctx : &s_testfs_ops_plain;

    if (use_context) {
        out->flags = VFS_FLAG_CONTEXT_PTR;
        out->open_p = fs->open_p;
        out->close_p = fs->close_p;
        out->read_p = fs->read_p;
        out->write_p = fs->write_p;
        out->lseek_p = fs->lseek_p;
        out->fstat_p = fs->fstat_p;
        out->fcntl_p = fs->fcntl_p;
        out->ioctl_p = fs->ioctl_p;
        out->fsync_p = fs->fsync_p;
        out->pread_p = fs->pread_p;
        out->pwrite_p = fs->pwrite_p;
#if VFS_SUPPORT_DIR
        out->stat_p = fs->dir->stat_p;
        out->mkdir_p = fs->dir->mkdir_p;
        out->rmdir_p = fs->dir->rmdir_p;
        out->unlink_p = fs->dir->unlink_p;
        out->rename_p = fs->dir->rename_p;
        out->access_p = fs->dir->access_p;
        out->truncate_p = fs->dir->truncate_p;
        out->utime_p = fs->dir->utime_p;
        out->opendir_p = fs->dir->opendir_p;
        out->readdir_p = fs->dir->readdir_p;
        out->readdir_r_p = fs->dir->readdir_r_p;
        out->telldir_p = fs->dir->telldir_p;
        out->seekdir_p = fs->dir->seekdir_p;
        out->closedir_p = fs->dir->closedir_p;
#endif
    } else {
        out->flags = VFS_FLAG_DEFAULT;
        out->open = fs->open;
        out->close = fs->close;
        out->read = fs->read;
        out->write = fs->write;
        out->lseek = fs->lseek;
        out->fstat = fs->fstat;
        out->fcntl = fs->fcntl;
        out->ioctl = fs->ioctl;
        out->fsync = fs->fsync;
        out->pread = fs->pread;
        out->pwrite = fs->pwrite;
#if VFS_SUPPORT_DIR
        out->stat = fs->dir->stat;
        out->mkdir = fs->dir->mkdir;
        out->rmdir = fs->dir->rmdir;
        out->unlink = fs->dir->unlink;
        out->rename = fs->dir->rename;
        out->access = fs->dir->access;
        out->truncate = fs->dir->truncate;
        out->utime = fs->dir->utime;
        out->opendir = fs->dir->opendir;
        out->readdir = fs->dir->readdir;
        out->readdir_r = fs->dir->readdir_r;
        out->telldir = fs->dir->telldir;
        out->seekdir = fs->dir->seekdir;
        out->closedir = fs->dir->closedir;
#endif
    }

#if VFS_SUPPORT_SELECT
    if (with_select) {
        out->start_select = s_testfs_select.start_select;
        out->end_select = s_testfs_select.end_select;
        out->socket_select = s_testfs_select.socket_select;
        out->stop_socket_select = s_testfs_select.stop_socket_select;
        out->stop_socket_select_isr = s_testfs_select.stop_socket_select_isr;
        out->get_socket_select_semaphore = s_testfs_select.get_socket_select_semaphore;
    }
#else
    (void) with_select;
#endif
}
