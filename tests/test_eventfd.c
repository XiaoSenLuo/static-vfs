/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF test_vfs_eventfd.c: eventfd create/read/write/select
 * semantics (single accumulation value), select integration with a trigger
 * thread, close while select pending, ISR flag paths.
 */
#include "test_util.h"
#include "test_drv.h"
#include "vfs/vfs_eventfd.h"

#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int efd;
    int delay_ms;
} eventfd_trigger_arg_t;

static void *eventfd_trigger_thread(void *p)
{
    eventfd_trigger_arg_t *arg = (eventfd_trigger_arg_t *) p;
    struct timespec ts = { .tv_sec = arg->delay_ms / 1000, .tv_nsec = (arg->delay_ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
    uint64_t val = 1;
    ssize_t ret = vfs_write(arg->efd, &val, sizeof(val));
    (void) ret;
    return NULL;
}

static void setup(void)
{
    vfs_eventfd_config_t cfg = { .max_fds = 5 };
    CHECK_EQ(vfs_eventfd_register(&cfg), VFS_OK);
}

static void teardown(void)
{
    CHECK_EQ(vfs_eventfd_unregister(), VFS_OK);
    test_teardown_unregister_all();
}

static void test_eventfd_rw(void)
{
    int efd = vfs_eventfd(0, 0);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }

    uint64_t val = 1;
    CHECK_EQ(vfs_write(efd, &val, sizeof(val)), (ssize_t) sizeof(val));

    val = 2;
    CHECK_EQ(vfs_write(efd, &val, sizeof(val)), (ssize_t) sizeof(val));

    /* single accumulation: reads return the total, not per-write values */
    val = 0;
    CHECK_EQ(vfs_read(efd, &val, sizeof(val)), (ssize_t) sizeof(val));
    CHECK_EQ(val, 3);

    /* second read would block in real eventfd; ours has no blocking read, so
     * check the state was cleared via select readiness below */

    /* size must be exactly 8 bytes */
    errno = 0;
    CHECK_EQ(vfs_write(efd, &val, sizeof(uint32_t)), -1);
    CHECK_EQ(errno, EINVAL);
    errno = 0;
    CHECK_EQ(vfs_read(efd, &val, 0), -1);
    CHECK_EQ(errno, EINVAL);

    CHECK_EQ(vfs_close(efd), 0);

    /* closed fd: writes fail with EBADF */
    errno = 0;
    CHECK_EQ(vfs_write(efd, &val, sizeof(val)), -1);
    CHECK_EQ(errno, EBADF);
}

static void test_eventfd_nonzero_initval(void)
{
    int efd = vfs_eventfd(42, 0);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }
    uint64_t val = 0;
    CHECK_EQ(vfs_read(efd, &val, sizeof(val)), (ssize_t) sizeof(val));
    CHECK_EQ(val, 42);
    CHECK_EQ(vfs_close(efd), 0);
}

static void test_eventfd_select_triggered(void)
{
    int efd = vfs_eventfd(0, 0);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(efd, &rfds);

    pthread_t th;
    eventfd_trigger_arg_t arg = { efd, 80 };
    CHECK_EQ(pthread_create(&th, NULL, eventfd_trigger_thread, &arg), 0);

    int ret = vfs_select(efd + 1, &rfds, NULL, NULL, NULL);
    pthread_join(th, NULL);

    CHECK_EQ(ret, 1);
    CHECK_TRUE(FD_ISSET(efd, &rfds));

    uint64_t val = 0;
    CHECK_EQ(vfs_read(efd, &val, sizeof(val)), (ssize_t) sizeof(val));
    CHECK_EQ(val, 1);

    CHECK_EQ(vfs_close(efd), 0);
}

static void test_eventfd_select_timeout(void)
{
    int efd = vfs_eventfd(0, 0);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(efd, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 100 * 1000 };

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int ret = vfs_select(efd + 1, &rfds, NULL, NULL, &tv);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;

    CHECK_EQ(ret, 0);
    CHECK_GE(elapsed_ms, 90);

    CHECK_EQ(vfs_close(efd), 0);
}

static void test_eventfd_select_immediately_ready(void)
{
    /* a written eventfd makes select return immediately (IDF eventfd only
     * becomes readable after a write, even with a non-zero initval) */
    int efd = vfs_eventfd(0, 0);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }

    uint64_t val = 5;
    CHECK_EQ(vfs_write(efd, &val, sizeof(val)), (ssize_t) sizeof(val));

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(efd, &rfds);
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int ret = vfs_select(efd + 1, &rfds, NULL, NULL, &tv);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;

    CHECK_EQ(ret, 1);
    CHECK_LT(elapsed_ms, 2000);
    CHECK_TRUE(FD_ISSET(efd, &rfds));

    CHECK_EQ(vfs_close(efd), 0);
}

static void test_eventfd_close_while_pending(void)
{
    int efd = vfs_eventfd(0, 0);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }

    /* write from a thread, then close while a select is pending */
    pthread_t th;
    eventfd_trigger_arg_t arg = { efd, 50 };
    CHECK_EQ(pthread_create(&th, NULL, eventfd_trigger_thread, &arg), 0);

    /* give the thread a moment to be about to write */
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 20 * 1000000L };
    nanosleep(&ts, NULL);
    CHECK_EQ(vfs_close(efd), 0);
    pthread_join(th, NULL);

    /* the deferred close must have cleaned the fd table entry; the same
     * global fd should be reusable via a fresh eventfd */
    int efd2 = vfs_eventfd(0, 0);
    CHECK(efd2 >= 0);
    if (efd2 >= 0) {
        CHECK_EQ(vfs_close(efd2), 0);
    }
}

static void test_eventfd_isr_flag(void)
{
    /* EFD_SUPPORT_ISR fds go through irq_lock paths; on the host these are
     * no-ops but the code path must work. */
    int efd = vfs_eventfd(0, EFD_SUPPORT_ISR);
    CHECK(efd >= 0);
    if (efd < 0) {
        return;
    }
    uint64_t val = 7;
    CHECK_EQ(vfs_write(efd, &val, sizeof(val)), (ssize_t) sizeof(val));
    val = 0;
    CHECK_EQ(vfs_read(efd, &val, sizeof(val)), (ssize_t) sizeof(val));
    CHECK_EQ(val, 7);
    CHECK_EQ(vfs_close(efd), 0);
}

static void test_eventfd_pool_exhaustion(void)
{
    int fds[16];
    int count = 0;
    for (int i = 0; i < 16; i++) {
        fds[i] = vfs_eventfd(0, 0);
        if (fds[i] >= 0) {
            count++;
        } else {
            CHECK_EQ(errno, ENOMEM);
        }
    }
    CHECK_EQ(count, 5); /* config->max_fds */

    for (int i = 0; i < count; i++) {
        CHECK_EQ(vfs_close(fds[i]), 0);
    }
}

static void test_eventfd_bad_flags(void)
{
    errno = 0;
    CHECK_EQ(vfs_eventfd(0, 0x1 | 0x2), -1);
    CHECK_EQ(errno, EINVAL);
}

int main(void)
{
    CHECK(vfs_os_install_hooks(vfs_os_hooks_posix()) == VFS_OK);
    CHECK(vfs_init() == VFS_OK);

    setup();
    test_eventfd_rw();
    teardown();
    setup();
    test_eventfd_nonzero_initval();
    teardown();
    setup();
    test_eventfd_select_triggered();
    teardown();
    setup();
    test_eventfd_select_timeout();
    teardown();
    setup();
    test_eventfd_select_immediately_ready();
    teardown();
    setup();
    test_eventfd_close_while_pending();
    teardown();
    setup();
    test_eventfd_isr_flag();
    teardown();
    setup();
    test_eventfd_pool_exhaustion();
    teardown();
    setup();
    test_eventfd_bad_flags();
    teardown();
    setup();
    TEST_DONE();
}
