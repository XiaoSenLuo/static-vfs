/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_fd.c: fd range registration with conflict
 * rollback, permanent fd registration, unregister clearing references.
 */
#include "test_util.h"
#include "test_drv.h"
#include "vfs_internal.h"

#include <errno.h>
#include <string.h>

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

static void test_fd_range(void)
{
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);

    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 0, 3), VFS_OK);
    /* [3,5) does not overlap [0,3): adjacent is fine */
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 3, 5), VFS_OK);
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 7, 5), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, MAX_FDS - 1, MAX_FDS + 1), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, -1, 2), VFS_ERR_INVALID_ARG);

    /* partial overlap must roll back the whole registration: [2,6) overlaps
     * fd 2 from [0,3), so fd 5 must remain unassigned */
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 2, 6), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_write(5, "x", 1), -1);
    CHECK_EQ(errno, EBADF);
    /* fd 2..4 still belong to the earlier registrations */
    CHECK_EQ(vfs_write(2, "a", 1), 1);
    CHECK_EQ(vfs_write(3, "a", 1), 1);
    CHECK_EQ(vfs_write(4, "a", 1), 1);
    CHECK_EQ(ctx.write_calls, 3);
}

static void test_fd_range_max(void)
{
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 0, MAX_FDS), VFS_OK);
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 0, 1), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, MAX_FDS, MAX_FDS), VFS_OK);
}

static void test_register_unregister_fd(void)
{
    vfs_id_t id = -1;
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);

    CHECK_EQ(vfs_register_with_id(&flat, &ctx, &id), VFS_OK);
    CHECK(id >= 0);

    int fd = -1;
    CHECK_EQ(vfs_register_fd(id, &fd), VFS_OK);
    CHECK(fd >= 0);

    /* permanent fd survives close and can be unregistered explicitly */
    CHECK_EQ(vfs_close(fd), 0);
    CHECK_EQ(vfs_write(fd, "a", 1), 1);
    CHECK_EQ(vfs_unregister_fd(id, fd), VFS_OK);
    CHECK_EQ(vfs_write(fd, "a", 1), -1);
    CHECK_EQ(errno, EBADF);
    CHECK_EQ(vfs_unregister_fd(id, fd), VFS_ERR_INVALID_ARG);

    /* register with explicit local fd; vfs_unregister_fd only accepts fds
     * whose local_fd equals the global fd (registered with local_fd=-1) */
    int fd2 = -1;
    CHECK_EQ(vfs_register_fd_with_local_fd(id, 4, true, &fd2), VFS_OK);
    CHECK(fd2 >= 0);
    CHECK_EQ(vfs_write(fd2, "z", 1), 1);
    CHECK_EQ(ctx.last_path[0], 0); /* flat fd-based drivers never see paths */
    CHECK_EQ(vfs_unregister_fd(id, fd2), VFS_ERR_INVALID_ARG);

    int fd3 = -1;
    CHECK_EQ(vfs_register_fd_with_local_fd(id, -1, true, &fd3), VFS_OK);
    CHECK(fd3 >= 0);
    CHECK_EQ(vfs_unregister_fd(id, fd3), VFS_OK);

    /* error paths */
    CHECK_EQ(vfs_register_fd(-1, &fd), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_register_fd(VFS_MAX_COUNT, &fd), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_register_fd(id, NULL), VFS_ERR_INVALID_ARG);
    CHECK_EQ(vfs_unregister_fd(id, MAX_FDS), VFS_ERR_INVALID_ARG);
}

static void test_unregister_vfs_clears_fds(void)
{
    vfs_id_t id = -1;
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);
    CHECK_EQ(vfs_register_with_id(&flat, &ctx, &id), VFS_OK);

    int fd = -1;
    CHECK_EQ(vfs_register_fd(id, &fd), VFS_OK);
    CHECK_EQ(vfs_write(fd, "a", 1), 1);

    CHECK_EQ(vfs_unregister_with_id(id), VFS_OK);
    errno = 0;
    CHECK_EQ(vfs_write(fd, "a", 1), -1);
    CHECK_EQ(errno, EBADF);
}

static void test_dump_smoke(void)
{
    vfs_id_t id = -1;
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);
    CHECK_EQ(vfs_register_with_id(&flat, &ctx, &id), VFS_OK);
    int fd = -1;
    CHECK_EQ(vfs_register_fd(id, &fd), VFS_OK);

    /* must not crash; output goes to stdout */
    vfs_dump_fds(stdout);
    vfs_dump_registered_paths(stdout);

    CHECK_EQ(vfs_unregister_fd(id, fd), VFS_OK);
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_fd_range();
    teardown();
    test_fd_range_max();
    teardown();
    test_register_unregister_fd();
    teardown();
    test_unregister_vfs_clears_fds();
    teardown();
    test_dump_smoke();
    teardown();
    TEST_DONE();
}
