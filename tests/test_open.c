/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_open.c / test_vfs_access.c: dispatch of
 * syscalls to the matching VFS, fd exhaustion rollback, read-only flag,
 * ENOSYS for unimplemented ops, ioctl/pread/pwrite plumbing.
 */
#include "test_util.h"
#include "test_drv.h"
#include "vfs_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>

static testfs_ctx_t ctx;

static void setup(void)
{
    testfs_init_ctx(&ctx);
    testfs_set_default_ctx(&ctx);
}

static void teardown(void)
{
    test_teardown_unregister_all();
}

static void test_open_close_read_write(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/tmp", ops, 0, NULL), VFS_OK);

    int fd = vfs_open("/tmp/test.txt", O_RDWR, 0600);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    CHECK_EQ(ctx.open_calls, 1);
    CHECK_STR_EQ(ctx.last_path, "/test.txt");

    char buf[16];
    CHECK_EQ(vfs_read(fd, buf, sizeof(buf)), (ssize_t) sizeof(buf));
    CHECK_EQ(ctx.read_calls, 1);

    CHECK_EQ(vfs_write(fd, "hello", 5), 5);
    CHECK_EQ(ctx.write_calls, 1);

    CHECK_EQ(vfs_lseek(fd, 42, SEEK_SET), 42);
    CHECK_EQ(ctx.lseek_calls, 1);

    struct stat st;
    CHECK_EQ(vfs_fstat(fd, &st), 0);
    CHECK_EQ(ctx.fstat_calls, 1);
    CHECK_EQ(st.st_size, 1234);

    CHECK_EQ(vfs_fcntl(fd, 3 /* F_GETFD */, 0), 0);
    CHECK_EQ(ctx.fcntl_calls, 1);

    CHECK_EQ(vfs_fsync(fd), 0);
    CHECK_EQ(ctx.fsync_calls, 1);

    CHECK_EQ(vfs_pread(fd, buf, 4, 0), 4);
    CHECK_EQ(ctx.pread_calls, 1);
    CHECK_EQ(vfs_pwrite(fd, buf, 4, 0), 4);
    CHECK_EQ(ctx.pwrite_calls, 1);

    CHECK_EQ(vfs_ioctl(fd, 1234), 1234);
    CHECK_EQ(ctx.ioctl_calls, 1);

    CHECK_EQ(vfs_close(fd), 0);
    CHECK_EQ(ctx.close_calls, 1);
}

static void test_open_failures(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/tmp", ops, 0, NULL), VFS_OK);

    /* unregistered path */
    errno = 0;
    CHECK_EQ(vfs_open("/other/test.txt", O_RDONLY, 0), -1);
    CHECK_EQ(errno, ENOENT);

    /* driver open failure propagates */
    ctx.open_fail = true;
    errno = 0;
    CHECK_EQ(vfs_open("/tmp/test.txt", O_RDONLY, 0), -1);
    CHECK_EQ(errno, ENOENT);
    ctx.open_fail = false;

    /* driver-local fd exhaustion: driver returns -1, errno ENOMEM */
    ctx.max_fds = 1;
    int fd1 = vfs_open("/tmp/a", O_RDONLY, 0);
    CHECK(fd1 >= 0);
    errno = 0;
    CHECK_EQ(vfs_open("/tmp/b", O_RDONLY, 0), -1);
    CHECK_EQ(errno, ENOMEM);
    CHECK_EQ(vfs_close(fd1), 0);
    ctx.max_fds = TESTFS_MAX_LOCAL_FDS;

    /* bad fds */
    errno = 0;
    CHECK_EQ(vfs_read(-1, NULL, 0), -1);
    CHECK_EQ(errno, EBADF);
    CHECK_EQ(vfs_write(MAX_FDS, "x", 1), -1);
    CHECK_EQ(errno, EBADF);
    CHECK_EQ(vfs_close(MAX_FDS), -1);
    CHECK_EQ(errno, EBADF);
}

static void test_global_fd_table_exhaustion(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/tmp", ops, 0, NULL), VFS_OK);

    /* MAX_FDS exceeds the driver's local fd count; keep a side buffer of the
     * fds we obtained and count how many succeeded. */
    static int fds[MAX_FDS + 8];
    int count = 0;
    int exhausted_seen = 0;
    for (int i = 0; i < MAX_FDS + 8; ++i) {
        int fd = vfs_open("/tmp/f", O_RDONLY, 0);
        if (fd >= 0) {
            fds[count++] = fd;
        } else {
            CHECK_EQ(errno, ENOMEM);
            exhausted_seen = 1;
            break;
        }
    }
    CHECK(exhausted_seen);
    CHECK_LE(count, MAX_FDS);

    /* the last failed open must have closed the driver fd (rollback):
     * close_calls includes the failed-open rollback. */
    CHECK_GT(ctx.close_calls, 0);

    for (int i = 0; i < count; ++i) {
        CHECK_EQ(vfs_close(fds[i]), 0);
    }
    /* all fds usable again */
    int fd = vfs_open("/tmp/f", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_close(fd), 0);
    }
}

static void test_readonly_flag(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/ro", ops, VFS_FLAG_READONLY_FS, NULL), VFS_OK);

    int fd = vfs_open("/ro/f.txt", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_close(fd), 0);
    }

    errno = 0;
    CHECK_EQ(vfs_open("/ro/f.txt", O_WRONLY, 0), -1);
    CHECK_EQ(errno, EROFS);
    errno = 0;
    CHECK_EQ(vfs_open("/ro/f.txt", O_RDWR, 0), -1);
    CHECK_EQ(errno, EROFS);
    errno = 0;
    CHECK_EQ(vfs_unlink("/ro/f.txt"), -1);
    CHECK_EQ(errno, EROFS);
    errno = 0;
    CHECK_EQ(vfs_rename("/ro/a", "/ro/b"), -1);
    CHECK_EQ(errno, EROFS);
    errno = 0;
    CHECK_EQ(vfs_mkdir("/ro/dir", 0777), -1);
    CHECK_EQ(errno, EROFS);
    errno = 0;
    CHECK_EQ(vfs_truncate("/ro/f", 0), -1);
    CHECK_EQ(errno, EROFS);
    errno = 0;
    CHECK_EQ(vfs_rmdir("/ro/dir"), -1);
    CHECK_EQ(errno, EROFS);
}

static void test_enosys_for_missing_ops(void)
{
    /* ops with most members NULL */
    static const vfs_fs_ops_t empty_ops = { 0 };
    CHECK_EQ(vfs_register_fs("/empty", &empty_ops, VFS_FLAG_STATIC, NULL), VFS_OK);

    errno = 0;
    CHECK_EQ(vfs_open("/empty/x", O_RDONLY, 0), -1);
    CHECK_EQ(errno, ENOSYS);

    errno = 0;
    CHECK_EQ(vfs_stat("/empty/x", NULL), -1);
    CHECK_EQ(errno, ENOSYS);
}

static void test_both_flavors(void)
{
    /* register one driver in context flavor and one in plain flavor; make
     * sure both dispatch correctly and do not interfere. */
    testfs_ctx_t ctx2;
    testfs_init_ctx(&ctx2);

    testfs_set_default_ctx(&ctx); /* plain flavor target */
    const vfs_fs_ops_t *plain = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/plain", plain, 0, NULL), VFS_OK);

    const vfs_fs_ops_t *withctx = testfs_get_ops(true);
    CHECK_EQ(vfs_register_fs("/ctx", withctx, VFS_FLAG_CONTEXT_PTR, &ctx2), VFS_OK);

    int fd = vfs_open("/plain/x", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_read(fd, (char[4]) { 0 }, 4), 4);
        CHECK_EQ(ctx.read_calls, 1);
        CHECK_EQ(ctx2.read_calls, 0);
        CHECK_EQ(vfs_close(fd), 0);
    }

    fd = vfs_open("/ctx/y", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_read(fd, (char[4]) { 0 }, 4), 4);
        CHECK_EQ(ctx2.read_calls, 1);
        CHECK_EQ(vfs_close(fd), 0);
    }
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_open_close_read_write();
    teardown();
    setup();
    test_open_failures();
    teardown();
    setup();
    test_global_fd_table_exhaustion();
    teardown();
    setup();
    test_readonly_flag();
    teardown();
    setup();
    test_enosys_for_missing_ops();
    teardown();
    setup();
    test_both_flavors();
    teardown();
    setup();
    TEST_DONE();
}
