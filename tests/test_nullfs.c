/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_nullfs.c: /dev/null registration and basic
 * read/write/lseek behavior.
 */
#include "test_util.h"
#include "test_drv.h"
#include "vfs/vfs_null.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void setup(void)
{
    CHECK_EQ(vfs_null_register(), VFS_OK);
}

static void teardown(void)
{
    test_teardown_unregister_all();
}

static void test_nullfs_rw(void)
{
    int fd = vfs_open("/dev/null", O_RDWR, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }

    const char buf[] = "testdata";
    CHECK_EQ(vfs_write(fd, buf, sizeof(buf)), (ssize_t) sizeof(buf));

    char rdbuf[8];
    CHECK_EQ(vfs_read(fd, rdbuf, sizeof(rdbuf)), 0); /* always EOF */

    CHECK_EQ(vfs_lseek(fd, 100, SEEK_SET), 0); /* lseek succeeds, position stays 0 */
    CHECK_EQ(vfs_lseek(fd, 100, SEEK_CUR), 0);
    CHECK_EQ(vfs_lseek(fd, 100, SEEK_END), 0);
    errno = 0;
    CHECK_EQ(vfs_lseek(fd, 0, 12345), -1);
    CHECK_EQ(errno, EINVAL);

    CHECK_EQ(vfs_fsync(fd), 0);

    CHECK_EQ(vfs_close(fd), 0);
}

static void test_nullfs_fstat(void)
{
    int fd = vfs_open("/dev/null", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    struct stat st;
    CHECK_EQ(vfs_fstat(fd, &st), 0);
    CHECK(S_ISCHR(st.st_mode));
    CHECK_EQ(vfs_close(fd), 0);
}

static void test_nullfs_wrong_access(void)
{
    int fd = vfs_open("/dev/null", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    /* write on a read-only null fd fails with EBADF from the driver */
    errno = 0;
    CHECK_EQ(vfs_write(fd, "x", 1), -1);
    CHECK_EQ(errno, EBADF);

    errno = 0;
    CHECK_EQ(vfs_read(fd, (char[4]) { 0 }, 4), 0); /* read OK, EOF */
    CHECK_EQ(vfs_close(fd), 0);

    int wfd = vfs_open("/dev/null", O_WRONLY, 0);
    CHECK(wfd >= 0);
    if (wfd >= 0) {
        CHECK_EQ(vfs_write(wfd, "y", 1), 1);
        errno = 0;
        CHECK_EQ(vfs_read(wfd, (char[4]) { 0 }, 4), -1);
        CHECK_EQ(errno, EBADF);
        CHECK_EQ(vfs_close(wfd), 0);
    }
}

static void test_nullfs_stat(void)
{
    struct stat st;
    CHECK_EQ(vfs_stat("/dev/null", &st), 0);
    CHECK(S_ISCHR(st.st_mode));

    errno = 0;
    CHECK_EQ(vfs_stat("/dev/notnull", &st), -1);
    CHECK_EQ(errno, ENOENT);
}

static void test_nullfs_too_many_fds(void)
{
    /* nullfs keeps 2 bits per fd in a uint32_t context: 16 slots */
    enum { NULLFS_CAPACITY = (int) (sizeof(uint32_t) * 4) };
    int fds[24];
    int count = 0;
    for (int i = 0; i < 24; i++) {
        fds[i] = vfs_open("/dev/null", O_RDWR, 0);
        if (fds[i] >= 0) {
            count++;
        } else {
            CHECK_EQ(errno, EMFILE);
        }
    }
    CHECK_EQ(count, NULLFS_CAPACITY);
    for (int i = 0; i < count; i++) {
        CHECK_EQ(vfs_close(fds[i]), 0);
    }
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_nullfs_rw();
    teardown();
    setup();
    test_nullfs_fstat();
    teardown();
    setup();
    test_nullfs_wrong_access();
    teardown();
    setup();
    test_nullfs_stat();
    teardown();
    setup();
    test_nullfs_too_many_fds();
    teardown();
    TEST_DONE();
}
