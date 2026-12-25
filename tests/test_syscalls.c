/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Exercises the libc syscall retarget layer (src/vfs_calls.c, compiled into
 * this test with -DVFS_SYSCALL_RETARGET=1): plain libc names must forward to
 * the vfs_* syscall face, with counters and errno matching the direct-call
 * tests (test_open.c / test_paths.c). plain select() is not exercised here:
 * on the MinGW host it would clash with the ws2_32 import, and vfs_select is
 * already covered by test_select.c.
 */
#define _GNU_SOURCE

#include "test_util.h"
#include "test_drv.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

/* mingw-w64 does not declare these POSIX names; the redeclarations below
 * match the retarget layer and are no-ops where the platform headers
 * already declare them. <sys/ioctl.h> is deliberately not included: glibc
 * declares cmd as unsigned long there. */
int fcntl(int fd, int cmd, ...);
int fsync(int fd);
ssize_t pread(int fd, void *dst, size_t size, off_t offset);
ssize_t pwrite(int fd, const void *src, size_t size, off_t offset);
int ioctl(int fd, int cmd, ...);
int link(const char *n1, const char *n2);
int readdir_r(DIR *pdir, struct dirent *entry, struct dirent **out_dirent);

#if defined(_WIN32)
/* Not retargeted on Windows hosts (msvcrt-declared variants conflict);
 * see src/vfs_calls.c. */
#define NO_PLAIN_READ_WRITE_STAT_UTIME_MKDIR 1
#endif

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

static void test_syscall_io(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/tmp", ops, 0, NULL), VFS_OK);

    int fd = open("/tmp/test.txt", O_RDWR, 0600);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    CHECK_EQ(ctx.open_calls, 1);
    CHECK_STR_EQ(ctx.last_path, "/test.txt");

    /* two-argument form: mode is garbage-but-ignored without O_CREAT */
    int fd2 = open("/tmp/other.txt", O_RDONLY);
    CHECK(fd2 >= 0);
    if (fd2 >= 0) {
        CHECK_EQ(close(fd2), 0);
    }

    char buf[16];
#ifndef NO_PLAIN_READ_WRITE_STAT_UTIME_MKDIR
    CHECK_EQ(read(fd, buf, sizeof(buf)), (ssize_t) sizeof(buf));
    CHECK_EQ(ctx.read_calls, 1);

    CHECK_EQ(write(fd, "hello", 5), 5);
    CHECK_EQ(ctx.write_calls, 1);
#endif

    CHECK_EQ(lseek(fd, 42, SEEK_SET), 42);
    CHECK_EQ(ctx.lseek_calls, 1);

    struct stat st;
    CHECK_EQ(fstat(fd, &st), 0);
    CHECK_EQ(ctx.fstat_calls, 1);
    CHECK_EQ(st.st_size, 1234);

    CHECK_EQ(fcntl(fd, 3 /* F_GETFD */, 0), 0);
    CHECK_EQ(ctx.fcntl_calls, 1);

    CHECK_EQ(fsync(fd), 0);
    CHECK_EQ(ctx.fsync_calls, 1);

    CHECK_EQ(pread(fd, buf, 4, 0), 4);
    CHECK_EQ(ctx.pread_calls, 1);
    CHECK_EQ(pwrite(fd, buf, 4, 0), 4);
    CHECK_EQ(ctx.pwrite_calls, 1);

    /* variadic args must reach the driver through the va_list plumbing */
    CHECK_EQ(ioctl(fd, 1234, 42, 43), 1234);
    CHECK_EQ(ctx.ioctl_calls, 1);

    CHECK_EQ(close(fd), 0);
    CHECK_EQ(ctx.close_calls, 2); /* fd2 closed above */
}

static void test_syscall_paths_and_dirs(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/tmp", ops, 0, NULL), VFS_OK);

#ifndef NO_PLAIN_READ_WRITE_STAT_UTIME_MKDIR
    struct stat st;
    CHECK_EQ(stat("/tmp/file.txt", &st), 0);
    CHECK_EQ(ctx.stat_calls, 1);
    CHECK_EQ(st.st_size, 4321);

    CHECK_EQ(mkdir("/tmp/dir", 0777), 0);
    CHECK_EQ(ctx.mkdir_calls, 1);
    CHECK_STR_EQ(ctx.last_arg_path, "/dir");

    CHECK_EQ(utime("/tmp/file.txt", NULL), 0);
    CHECK_EQ(ctx.utime_calls, 1);
#endif

    CHECK_EQ(rmdir("/tmp/dir"), 0);
    CHECK_EQ(ctx.rmdir_calls, 1);

    CHECK_EQ(access("/tmp/file.txt", R_OK), 0);
    CHECK_EQ(ctx.access_calls, 1);

    CHECK_EQ(truncate("/tmp/file.txt", 8), 0);
    CHECK_EQ(ctx.truncate_calls, 1);

    CHECK_EQ(unlink("/tmp/file.txt"), 0);
    CHECK_EQ(ctx.unlink_calls, 1);

    CHECK_EQ(rename("/tmp/a", "/tmp/b"), 0);
    CHECK_EQ(ctx.rename_calls, 1);

    /* link/ftruncate are not implemented by testfs: forwarding still reaches
     * the dispatch and reports ENOSYS */
    errno = 0;
    CHECK_EQ(link("/tmp/a", "/tmp/b"), -1);
    CHECK_EQ(errno, ENOSYS);

    int fd = open("/tmp/f", O_RDONLY);
    CHECK(fd >= 0);
    if (fd >= 0) {
        errno = 0;
        CHECK_EQ(ftruncate(fd, 4), -1);
        CHECK_EQ(errno, ENOSYS);
        CHECK_EQ(close(fd), 0);
    }

    DIR *dir = opendir("/tmp/dir");
    CHECK(dir != NULL);
    if (dir != NULL) {
        CHECK_EQ(ctx.opendir_calls, 1);

        struct dirent *entry = readdir(dir);
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK_STR_EQ(entry->d_name, "alpha");
        }

        CHECK_EQ(telldir(dir), 1);
        CHECK_EQ(ctx.telldir_calls, 1);

        seekdir(dir, 3);
        CHECK_EQ(ctx.seekdir_calls, 1);
        entry = readdir(dir);
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK_STR_EQ(entry->d_name, "delta");
        }

        rewinddir(dir);
        entry = readdir(dir);
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK_STR_EQ(entry->d_name, "alpha");
        }

        struct dirent dent;
        struct dirent *out = NULL;
        CHECK_EQ(readdir_r(dir, &dent, &out), 0);
        CHECK(out == &dent);
        if (out == &dent) {
            CHECK_STR_EQ(out->d_name, "beta");
        }

        CHECK_EQ(closedir(dir), 0);
        CHECK_EQ(ctx.closedir_calls, 1);
    }
}

static void test_syscall_failures(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/tmp", ops, 0, NULL), VFS_OK);

    errno = 0;
    CHECK_EQ(open("/nope/such.txt", O_RDONLY), -1);
    CHECK_EQ(errno, ENOENT);

    errno = 0;
    CHECK_EQ(close(-1), -1);
    CHECK_EQ(errno, EBADF);

#ifndef NO_PLAIN_READ_WRITE_STAT_UTIME_MKDIR
    errno = 0;
    CHECK_EQ(read(-1, NULL, 0), -1);
    CHECK_EQ(errno, EBADF);
#endif

    errno = 0;
    CHECK_EQ(opendir("/nope/dir"), NULL);
    CHECK_EQ(errno, ENOENT);
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_syscall_io();
    teardown();
    setup();
    test_syscall_paths_and_dirs();
    teardown();
    setup();
    test_syscall_failures();
    teardown();
    setup();
    TEST_DONE();
}
