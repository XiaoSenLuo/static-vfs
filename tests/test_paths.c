/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_paths.c: prefix registration/validation,
 * longest-prefix matching, fallback VFS, path translation.
 */
#include "test_util.h"
#include "test_drv.h"
#include "vfs_internal.h"

#include <errno.h>
#include <fcntl.h>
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

static void test_prefix_registration(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);

    CHECK(vfs_register_fs("/data1", ops, 0, NULL) == VFS_OK);
    CHECK(vfs_register_fs("/data2", ops, 0, NULL) == VFS_OK);
    CHECK(vfs_register_fs("/data", ops, 0, NULL) == VFS_OK);
    /* duplicate prefixes are allowed (IDF semantics); longest match wins */
    CHECK(vfs_register_fs("/data", ops, 0, NULL) == VFS_OK);
    CHECK(vfs_register_fs("data3", ops, 0, NULL) == VFS_ERR_INVALID_ARG);
    CHECK(vfs_register_fs("/data3/", ops, 0, NULL) == VFS_ERR_INVALID_ARG);
    CHECK(vfs_register_fs("/", ops, 0, NULL) == VFS_ERR_INVALID_ARG);
    CHECK(vfs_register_fs(NULL, ops, 0, NULL) == VFS_ERR_INVALID_ARG);

    /* path prefix too long */
    char long_path[VFS_PATH_MAX + 2];
    memset(long_path, 'x', sizeof(long_path) - 1);
    long_path[0] = '/';
    long_path[sizeof(long_path) - 1] = 0;
    CHECK(vfs_register_fs(long_path, ops, 0, NULL) == VFS_ERR_INVALID_ARG);

    /* max length prefix (VFS_PATH_MAX) is accepted */
    char max_path[VFS_PATH_MAX + 1];
    memset(max_path, 'y', sizeof(max_path) - 1);
    max_path[0] = '/';
    max_path[VFS_PATH_MAX] = 0;
    CHECK(vfs_register_fs(max_path, ops, 0, NULL) == VFS_OK);
}

static void test_prefix_max_count(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    char path[16];
    for (int i = 0; i < VFS_MAX_COUNT; ++i) {
        snprintf(path, sizeof(path), "/mnt%d", i);
        CHECK_EQ(vfs_register_fs(path, ops, 0, NULL), VFS_OK);
    }
    snprintf(path, sizeof(path), "/mnt_extra");
    CHECK_EQ(vfs_register_fs(path, ops, 0, NULL), VFS_ERR_NO_MEM);
}

static void test_prefix_matching(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);

    CHECK_EQ(vfs_register_fs("/data1", ops, 0, NULL), VFS_OK);
    CHECK_EQ(vfs_register_fs("/data2", ops, 0, NULL), VFS_OK);
    CHECK_EQ(vfs_register_fs("/data", ops, 0, NULL), VFS_OK);

    /* matching "/data1/foo.txt" should not match "/data" prefix */
    int fd = vfs_open("/data1/foo.txt", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_STR_EQ(ctx.last_path, "/foo.txt");
        CHECK_EQ(vfs_close(fd), 0);
    }

    /* exact prefix match translates to "/" */
    fd = vfs_open("/data2", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_STR_EQ(ctx.last_path, "/");
        CHECK_EQ(vfs_close(fd), 0);
    }

    /* longest prefix wins */
    fd = vfs_open("/data/file.txt", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_STR_EQ(ctx.last_path, "/file.txt");
        CHECK_EQ(vfs_close(fd), 0);
    }

    /* "/data1" must not match for "/data" and vice versa */
    CHECK_EQ(vfs_open("/data1xyz", O_RDONLY, 0), -1);
    CHECK_EQ(errno, ENOENT);
}

static void test_fallback_vfs(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);

    /* empty base path registers a fallback VFS handled by vfs_register */
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);
    CHECK_EQ(vfs_register("", &flat, &ctx), VFS_OK);

    CHECK_EQ(vfs_register_fs("/spiflash", ops, 0, NULL), VFS_OK);

    /* non-matching path goes to fallback */
    int fd = vfs_open("/foobar.txt", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_STR_EQ(ctx.last_path, "/foobar.txt");
        CHECK_EQ(vfs_close(fd), 0);
    }

    /* matching path goes to the prefix VFS, not fallback */
    fd = vfs_open("/spiflash/foo.txt", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_STR_EQ(ctx.last_path, "/foo.txt");
        CHECK_EQ(vfs_close(fd), 0);
    }
}

static void test_unregister(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/data", ops, 0, NULL), VFS_OK);
    CHECK_EQ(vfs_unregister_fs("/data"), VFS_OK);
    CHECK_EQ(vfs_unregister_fs("/data"), VFS_ERR_INVALID_STATE);
    CHECK_EQ(vfs_open("/data/foo.txt", O_RDONLY, 0), -1);
    CHECK_EQ(errno, ENOENT);

    /* re-register works after unregister */
    CHECK_EQ(vfs_register_fs("/data", ops, 0, NULL), VFS_OK);
    int fd = vfs_open("/data/foo.txt", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_close(fd), 0);
    }
}

static void test_path_translation_dir_ops(void)
{
    const vfs_fs_ops_t *ops = testfs_get_ops(false);
    struct stat st;

    CHECK_EQ(vfs_register_fs("/dir", ops, 0, NULL), VFS_OK);

    CHECK_EQ(vfs_stat("/dir/file.txt", &st), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/file.txt");
    CHECK_EQ(vfs_stat("/dir", &st), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/");
    CHECK_EQ(vfs_mkdir("/dir/newdir", 0777), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/newdir");
    CHECK_EQ(vfs_unlink("/dir/f.txt"), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/f.txt");
    CHECK_EQ(vfs_rename("/dir/a", "/dir/b"), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/a");
    CHECK_EQ(vfs_access("/dir/c", R_OK), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/c");
    CHECK_EQ(vfs_truncate("/dir/c", 10), 0);
    CHECK_STR_EQ(ctx.last_arg_path, "/c");
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_prefix_registration();
    teardown();
    test_prefix_max_count();
    teardown();
    test_prefix_matching();
    teardown();
    test_fallback_vfs();
    teardown();
    test_unregister();
    teardown();
    test_path_translation_dir_ops();
    teardown();
    TEST_DONE();
}
