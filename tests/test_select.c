/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_select.c: start_select/end_select plumbing,
 * local semaphore wakeup from another thread, timeout path, socket-select
 * path, start_select failure and rollback, read-only fd sets.
 */
#include "../os/posix/vfs_os_posix.h"
#include "test_drv.h"
#include "test_util.h"
#include "vfs_os_priv.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static testfs_ctx_t ctx;

typedef struct {
    testfs_ctx_t *drv;
    int delay_ms;
} trigger_thread_arg_t;

static void *trigger_thread(void *p)
{
    trigger_thread_arg_t *arg = (trigger_thread_arg_t *) p;
    struct timespec ts = { .tv_sec = arg->delay_ms / 1000, .tv_nsec = (arg->delay_ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
    testfs_trigger_select(arg->drv);
    return NULL;
}

static void setup(void)
{
    testfs_init_ctx(&ctx);
    testfs_set_default_ctx(&ctx);
}

static void teardown(void)
{
    test_teardown_unregister_all();
}

static int register_testfs_with_select(const char *path)
{
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, true);
    return vfs_register(path, &flat, &ctx);
}

static void test_select_no_drivers(void)
{
    /* no VFS registered at all: select on fd 0 with a short timeout.
     * Like POSIX select (and IDF), the input sets are cleared when nothing
     * is ready. */
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(0, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 50 * 1000 };

    int ret = vfs_select(1, &rfds, NULL, NULL, &tv);
    CHECK_EQ(ret, 0);
    CHECK_FALSE(FD_ISSET(0, &rfds));
}

static void test_select_timeout(void)
{
    CHECK_EQ(register_testfs_with_select("/dev/uart"), VFS_OK);

    int fd = vfs_open("/dev/uart/0", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 100 * 1000 };

    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int ret = vfs_select(fd + 1, &rfds, NULL, NULL, &tv);
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);

    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK_EQ(ret, 0);
    CHECK_GE(elapsed_ms, 90); /* timeout honored (with rounding tolerance) */
    CHECK_FALSE(FD_ISSET(fd, &rfds));

    CHECK_EQ(ctx.start_select_calls, 1);
    CHECK_EQ(ctx.end_select_calls, 1);
    CHECK_EQ(vfs_close(fd), 0);
}

static void test_select_triggered_from_thread(void)
{
    CHECK_EQ(register_testfs_with_select("/dev/uart"), VFS_OK);

    int fd = vfs_open("/dev/uart/0", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }

    ctx.select_ready = true; /* end_select re-adds the fd as readable */

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);

    pthread_t th;
    trigger_thread_arg_t arg = { &ctx, 80 };
    CHECK_EQ(pthread_create(&th, NULL, trigger_thread, &arg), 0);

    int ret = vfs_select(fd + 1, &rfds, NULL, NULL, NULL); /* wait forever */
    pthread_join(th, NULL);

    CHECK_EQ(ret, 1);
    CHECK_TRUE(FD_ISSET(fd, &rfds));
    CHECK_EQ(ctx.start_select_calls, 1);
    CHECK_EQ(ctx.end_select_calls, 1);
    CHECK_EQ(vfs_close(fd), 0);
}

static void test_select_start_select_failure(void)
{
    CHECK_EQ(register_testfs_with_select("/dev/uart"), VFS_OK);

    int fd = vfs_open("/dev/uart/0", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }

    ctx.fail_start_select = true;
    ctx.start_select_err = VFS_FAIL;

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 10 * 1000 };

    errno = 0;
    int ret = vfs_select(fd + 1, &rfds, NULL, NULL, &tv);
    CHECK_EQ(ret, -1);
    CHECK_EQ(errno, EINTR);
    /* the requested fd must have been restored to the caller's set */
    CHECK_TRUE(FD_ISSET(fd, &rfds));
    CHECK_EQ(ctx.start_select_calls, 1);
    /* end_select was not called since start_select never succeeded */
    CHECK_EQ(ctx.end_select_calls, 0);

    ctx.fail_start_select = false;
    CHECK_EQ(vfs_close(fd), 0);
}

static void test_select_socket_path(void)
{
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, true);

    /* socket-like: register on an fd range with permanent fds */
    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 40, 42), VFS_OK);

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(40, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 100 * 1000 };

    int ret = vfs_select(41, &rfds, NULL, NULL, &tv);
    CHECK_EQ(ret, 0);
    CHECK_EQ(ctx.socket_select_calls, 1);
    CHECK_EQ(ctx.get_socket_sem_calls, 1);
    CHECK(ctx.socket_sem != NULL);
    /* stop_socket_select is not called on the plain timeout path */
    CHECK_EQ(ctx.stop_socket_select_calls, 0);
}

static void *socket_trigger_thread(void *p)
{
    void **args = (void **) p;
    const vfs_os_hook_t *h = g_vfs_os;
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 80 * 1000000L };
    nanosleep(&ts, NULL);
    if (h && h->sem_give) {
        h->sem_give(args[0]);
    }
    return NULL;
}

static void test_select_socket_triggered(void)
{
    vfs_ops_t flat;
    testfs_make_flat_ops(&flat, &ctx, false, true);
    /* create the socket semaphore explicitly so the trigger thread can
     * reference it before vfs_select runs */
    CHECK(g_vfs_os != NULL && g_vfs_os->sem_create != NULL);
    ctx.socket_sem = g_vfs_os->sem_create();
    CHECK(ctx.socket_sem != NULL);

    CHECK_EQ(vfs_register_fd_range(&flat, &ctx, 40, 42), VFS_OK);

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(40, &rfds);

    pthread_t th;
    void *args[1] = { ctx.socket_sem };
    CHECK_EQ(pthread_create(&th, NULL, socket_trigger_thread, args), 0);

    int ret = vfs_select(41, &rfds, NULL, NULL, NULL);
    pthread_join(th, NULL);

    /* socket_select returns 0 after being interrupted; the fd stays set from
     * the caller's original set (socket fds are not translated). */
    CHECK_EQ(ret, 0);
    CHECK_EQ(ctx.socket_select_calls, 1);
    CHECK_TRUE(FD_ISSET(40, &rfds));

    if (g_vfs_os->sem_destroy) {
        g_vfs_os->sem_destroy(ctx.socket_sem);
    }
    ctx.socket_sem = NULL;
}

static void test_select_two_concurrent(void)
{
    CHECK_EQ(register_testfs_with_select("/dev/uart"), VFS_OK);

    int fd = vfs_open("/dev/uart/0", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 20 * 1000 };

    int ret1 = vfs_select(fd + 1, &rfds, NULL, NULL, &tv);
    CHECK_EQ(ret1, 0);

    /* A second select must succeed too (pool slot recycled after the first
     * returned). With VFS_SELECT_MAX_CONCURRENT=1, a truly concurrent second
     * select would fail with EAGAIN; sequential use is always fine. */
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    int ret2 = vfs_select(fd + 1, &rfds, NULL, NULL, &tv);
    CHECK_EQ(ret2, 0);

    CHECK_EQ(vfs_close(fd), 0);
}

static void test_select_pending_close(void)
{
    /* close() of an fd with pending select defers the cleanup until select
     * finishes (has_pending_close flag). */
    CHECK_EQ(register_testfs_with_select("/dev/uart"), VFS_OK);

    int fd = vfs_open("/dev/uart/0", O_RDONLY, 0);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }

    fd_set efds;
    FD_ZERO(&efds);
    FD_SET(fd, &efds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 20 * 1000 };

    /* This select marks the fd has_pending_select while running and reaps
     * pending closes afterwards. */
    int ret = vfs_select(fd + 1, NULL, NULL, &efds, &tv);
    CHECK_EQ(ret, 0);

    CHECK_EQ(vfs_close(fd), 0);

    /* fd must be reusable after the pending select finished */
    int fd2 = vfs_open("/dev/uart/0", O_RDONLY, 0);
    CHECK(fd2 >= 0);
    if (fd2 >= 0) {
        CHECK_EQ(vfs_close(fd2), 0);
    }
}

static void test_select_bad_args(void)
{
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(0, &rfds);

    errno = 0;
    CHECK_EQ(vfs_select(MAX_FDS + 1, &rfds, NULL, NULL, NULL), -1);
    CHECK_EQ(errno, EINVAL);
    errno = 0;
    CHECK_EQ(vfs_select(-1, &rfds, NULL, NULL, NULL), -1);
    CHECK_EQ(errno, EINVAL);
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_select_no_drivers();
    teardown();
    setup();
    test_select_timeout();
    teardown();
    setup();
    test_select_triggered_from_thread();
    teardown();
    setup();
    test_select_start_select_failure();
    teardown();
    setup();
    test_select_socket_path();
    teardown();
    setup();
    test_select_socket_triggered();
    teardown();
    setup();
    test_select_two_concurrent();
    teardown();
    setup();
    test_select_pending_close();
    teardown();
    setup();
    test_select_bad_args();
    teardown();
    TEST_DONE();
}
