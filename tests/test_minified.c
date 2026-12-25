/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_minified.c: verifies the minify/deep-copy
 * path of vfs_register (flat form) — after registration the caller may
 * destroy its own structures, the library keeps a pooled copy — and the
 * reference (STATIC) semantics of vfs_register_fs.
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

static void test_flat_registration_deep_copies(void)
{
    /* flat ops live on the stack here; the library minifies + deep-copies
     * them into static pools at registration */
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, false);

    CHECK_EQ(vfs_register("/stack", &flat, &ctx), VFS_OK);

    /* destroy the caller's copy */
    memset(&flat, 0, sizeof(flat));

    /* the pooled (minified + copied) ops still work */
    int fd = vfs_open("/stack/x", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_read(fd, (char[4]) { 0 }, 4), 4);
        CHECK_EQ(ctx.read_calls, 1);
        CHECK_EQ(vfs_close(fd), 0);
    }

    vfs_dir_t *dir = vfs_opendir("/stack");
    CHECK(dir != NULL);
    if (dir) {
        struct dirent *e = vfs_readdir(dir);
        CHECK(e != NULL);
        if (e) {
            CHECK_STR_EQ(e->d_name, "alpha");
        }
        CHECK_EQ(vfs_closedir(dir), 0);
    }

    /* unregister must not touch the caller's memory either */
    CHECK_EQ(vfs_unregister("/stack"), VFS_OK);
}

static void test_static_registration_references(void)
{
    /* STATIC registration must reference the provided object, not copy it */
    const vfs_fs_ops_t *static_ops = testfs_get_ops(true);

    CHECK_EQ(vfs_register_fs("/static", static_ops, VFS_FLAG_STATIC | VFS_FLAG_CONTEXT_PTR, &ctx), VFS_OK);

    const vfs_entry_t *entry = get_vfs_for_path("/static/file");
    CHECK(entry != NULL);
    if (entry) {
        CHECK_EQ((const void *) entry->vfs, (const void *) static_ops);
    }

    /* works after registration */
    int fd = vfs_open("/static/y", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_read(fd, (char[4]) { 0 }, 4), 4);
        CHECK_EQ(ctx.read_calls, 1);
        CHECK_EQ(vfs_close(fd), 0);
    }

    /* non-STATIC registration deep-copies: entry->vfs != provided pointer */
    const vfs_fs_ops_t *plain_ops = testfs_get_ops(false);
    CHECK_EQ(vfs_register_fs("/copied", plain_ops, 0, NULL), VFS_OK);
    const vfs_entry_t *entry2 = get_vfs_for_path("/copied/file");
    CHECK(entry2 != NULL);
    if (entry2) {
        CHECK_NE((const void *) entry2->vfs, (const void *) plain_ops);
    }

    /* STATIC flag is rejected by the flat-form API (it always copies) */
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, true, false);
    flat.flags |= VFS_FLAG_STATIC;
    CHECK_EQ(vfs_register("/static2", &flat, &ctx), VFS_ERR_INVALID_ARG);
}

static void test_partial_ops_copy(void)
{
    /* A driver with only fs ops (no dir) must not allocate/consume a dir
     * pool slot; open/read still work. */
    static vfs_fs_ops_t minimal;
    const vfs_fs_ops_t *full = testfs_get_ops(false);
    const vfs_fs_ops_t tmp = {
        .open = full->open,
        .close = full->close,
        .read = full->read,
        .write = full->write,
    };
    memcpy(&minimal, &tmp, sizeof(tmp));

    CHECK_EQ(vfs_register_fs("/minimal", &minimal, VFS_FLAG_STATIC, NULL), VFS_OK);

    int fd = vfs_open("/minimal/f", O_RDWR, 0);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(vfs_read(fd, (char[2]) { 0 }, 2), 2);
        CHECK_EQ(vfs_write(fd, "x", 1), 1);
        CHECK_EQ(vfs_close(fd), 0);
    }

    errno = 0;
    CHECK_EQ(vfs_stat("/minimal/f", NULL), -1);
    CHECK_EQ(errno, ENOSYS);
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_flat_registration_deep_copies();
    teardown();
    setup();
    test_static_registration_references();
    teardown();
    setup();
    test_partial_ops_copy();
    teardown();
    setup();
    TEST_DONE();
}
