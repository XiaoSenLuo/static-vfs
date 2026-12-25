/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Demonstrates three backend flavors coexisting in one static-vfs instance,
 * mirroring how ESP-IDF mixes uart, filesystem and lwip-socket backends:
 *
 *   1. uart-like device : flat vfs_ops_t + context pointer, registered with
 *      vfs_register() (deep-copied/minified by the library, like the IDF
 *      esp_vfs_register() path used by uart drivers)
 *   2. ram filesystem   : static const vfs_fs_ops_t registered with
 *      vfs_register_fs(..., VFS_FLAG_STATIC, ...) (zero-copy reference)
 *   3. socket stack     : vfs_register_fd_range() with socket_select, like
 *      the lwip integration
 *
 * A producer thread writes into the "uart" while the main thread selects on
 * it, demonstrating I/O multiplexing through the OS-hook semaphore.
 */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "../../os/posix/vfs_os_posix.h"
#include "vfs/vfs.h"

/* The os-hook table; example drivers capture the hook functions they need
 * through these shims, exactly like an integrated driver would. */
static const vfs_os_hook_t *g_hooks;

#define HOOK(field) (g_hooks ? g_hooks->field : NULL)

void (*g_vfs_os_sem_give)(void *);
bool (*g_vfs_os_sem_take)(void *, uint32_t);

/* ---------------------------------------------------------------- */
/* 1. uart-like device driver (context flavor, flat registration)   */
/* ---------------------------------------------------------------- */

#define UART_BUF_SIZE 64

typedef struct {
    unsigned char buf[UART_BUF_SIZE];
    volatile size_t rd, wr;
    vfs_select_sem_t sel_sem;
} uart_dev_t;

static uart_dev_t s_uart;

static int uart_open_p(void *ctx, const char *path, int flags, int mode)
{
    (void) ctx; (void) flags; (void) mode;
    if (strcmp(path, "/0") != 0) {
        errno = ENOENT;
        return -1;
    }
    return 0; /* single local fd */
}

static int uart_close_p(void *ctx, int fd)
{
    (void) ctx; (void) fd;
    return 0;
}

static ssize_t uart_write_p(void *ctx, int fd, const void *data, size_t size)
{
    (void) ctx; (void) fd;
    uart_dev_t *u = &s_uart;
    size_t written = 0;
    while (written < size) {
        size_t next = (u->wr + 1) % UART_BUF_SIZE;
        if (next == u->rd) {
            break; /* full */
        }
        u->buf[u->wr] = ((const unsigned char *) data)[written++];
        u->wr = next;
    }
    /* wake up a pending select (task or ISR style both end up here) */
    if (u->sel_sem.sem && g_vfs_os_sem_give) {
        g_vfs_os_sem_give(u->sel_sem.sem);
    }
    return (ssize_t) written;
}

static ssize_t uart_read_p(void *ctx, int fd, void *dst, size_t size)
{
    (void) ctx; (void) fd;
    uart_dev_t *u = &s_uart;
    size_t n = 0;
    while (n < size && u->rd != u->wr) {
        ((unsigned char *) dst)[n++] = u->buf[u->rd];
        u->rd = (u->rd + 1) % UART_BUF_SIZE;
    }
    if (n == 0) {
        return 0; /* would be EAGAIN with O_NONBLOCK; keep it simple */
    }
    return (ssize_t) n;
}

static vfs_err_t uart_start_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
                                   vfs_select_sem_t sem, void **end_select_args)
{
    (void) nfds; (void) writefds; (void) exceptfds;
    if (readfds && FD_ISSET(0, readfds)) {
        s_uart.sel_sem = sem;
        *end_select_args = &s_uart;
    }
    return VFS_OK;
}

static vfs_err_t uart_end_select(void *end_select_args)
{
    (void) end_select_args;
    s_uart.sel_sem.sem = NULL;
    return VFS_OK;
}

static const vfs_ops_t s_uart_ops = {
    .flags = VFS_FLAG_CONTEXT_PTR,
    .open_p = uart_open_p,
    .close_p = uart_close_p,
    .read_p = uart_read_p,
    .write_p = uart_write_p,
#if VFS_SUPPORT_SELECT
    .start_select = uart_start_select,
    .end_select = uart_end_select,
#endif
};

/* ---------------------------------------------------------------- */
/* 2. tiny ram filesystem (static const ops, register_fs + STATIC)  */
/* ---------------------------------------------------------------- */

static char s_ram_file[128];
static size_t s_ram_len;

static int ramfs_open(const char *path, int flags, int mode)
{
    (void) mode;
    if (strcmp(path, "/hello.txt") != 0) {
        errno = ENOENT;
        return -1;
    }
    (void) flags;
    return 0;
}

static int ramfs_close(int fd)
{
    (void) fd;
    return 0;
}

static ssize_t ramfs_write(int fd, const void *data, size_t size)
{
    (void) fd;
    if (size > sizeof(s_ram_file)) {
        size = sizeof(s_ram_file);
    }
    memcpy(s_ram_file, data, size);
    s_ram_len = size;
    return (ssize_t) size;
}

static ssize_t ramfs_read(int fd, void *dst, size_t size)
{
    (void) fd;
    size_t n = size < s_ram_len ? size : s_ram_len;
    memcpy(dst, s_ram_file, n);
    s_ram_len -= n;
    memmove(s_ram_file, s_ram_file + n, s_ram_len);
    return (ssize_t) n;
}

static const vfs_fs_ops_t s_ramfs_ops = {
    .open = ramfs_open,
    .close = ramfs_close,
    .read = ramfs_read,
    .write = ramfs_write,
};

/* ---------------------------------------------------------------- */
/* 3. socket-stack stand-in (fd range + socket_select)              */
/* ---------------------------------------------------------------- */

static void *s_socket_sem;

static int socket_select_stub(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds,
                              struct timeval *timeout)
{
    (void) nfds; (void) readfds; (void) writefds; (void) errorfds;
    uint32_t ms = VFS_OS_WAIT_FOREVER;
    if (timeout) {
        ms = (uint32_t) ((uint64_t) timeout->tv_sec * 1000u + ((uint64_t) timeout->tv_usec + 999u) / 1000u);
    }
    if (g_vfs_os_sem_take) {
        g_vfs_os_sem_take(s_socket_sem, ms);
    }
    return 0;
}

static void socket_stop_select(void *sem)
{
    (void) sem;
    if (g_vfs_os_sem_give) {
        g_vfs_os_sem_give(s_socket_sem);
    }
}

static void *socket_get_sem(void)
{
    return s_socket_sem;
}

static const vfs_ops_t s_socket_ops = {
    .flags = VFS_FLAG_DEFAULT,
#if VFS_SUPPORT_SELECT
    .socket_select = socket_select_stub,
    .stop_socket_select = socket_stop_select,
    .get_socket_select_semaphore = socket_get_sem,
#endif
};

/* ---------------------------------------------------------------- */
/* Producer thread for the select demo                              */
/* ---------------------------------------------------------------- */

typedef struct {
    const char *text;
    int delay_ms;
} producer_arg_t;

static void *producer_thread(void *arg)
{
    producer_arg_t *a = (producer_arg_t *) arg;
    struct timespec ts = { .tv_sec = a->delay_ms / 1000, .tv_nsec = (a->delay_ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);

    int fd = vfs_open("/dev/uart0/0", O_RDWR, 0);
    if (fd >= 0) {
        vfs_write(fd, a->text, strlen(a->text));
        vfs_close(fd);
    }
    return NULL;
}

/* The os-hook table; see the shims above. */
int main(void)
{
    g_hooks = vfs_os_hooks_posix();
    g_vfs_os_sem_give = HOOK(sem_give);
    g_vfs_os_sem_take = HOOK(sem_take);

    if (vfs_os_install_hooks(g_hooks) != VFS_OK) {
        fprintf(stderr, "install hooks failed\n");
        return 1;
    }
    if (vfs_init() != VFS_OK) {
        fprintf(stderr, "vfs_init failed\n");
        return 1;
    }

    /* backend 1: uart (flat registration -> deep copy into static pools) */
    if (vfs_register("/dev/uart0", &s_uart_ops, NULL) != VFS_OK) {
        fprintf(stderr, "uart register failed\n");
        return 1;
    }

    /* backend 2: ramfs (static const ops -> zero-copy reference) */
    if (vfs_register_fs("/ram", &s_ramfs_ops, VFS_FLAG_STATIC, NULL) != VFS_OK) {
        fprintf(stderr, "ramfs register failed\n");
        return 1;
    }

    /* backend 3: socket stand-in on fd range [30, 32) */
    s_socket_sem = HOOK(sem_create)();
    if (vfs_register_fd_range(&s_socket_ops, NULL, 30, 32) != VFS_OK) {
        fprintf(stderr, "socket register failed\n");
        return 1;
    }

    vfs_dump_registered_paths(stdout);

    /* --- exercise the ramfs backend --- */
    int fd = vfs_open("/ram/hello.txt", O_RDWR, 0);
    if (fd < 0) {
        fprintf(stderr, "ramfs open failed: errno=%d\n", errno);
        return 1;
    }
    const char *msg = "hello from static-vfs";
    ssize_t n = vfs_write(fd, msg, strlen(msg));
    printf("ramfs: wrote %zd bytes\n", n);

    char buf[64] = { 0 };
    n = vfs_read(fd, buf, sizeof(buf) - 1);
    printf("ramfs: read back %zd bytes: \"%s\"\n", n, buf);
    vfs_close(fd);

    /* --- exercise select on the uart backend --- */
    fd = vfs_open("/dev/uart0/0", O_RDWR, 0);
    if (fd < 0) {
        fprintf(stderr, "uart open failed: errno=%d\n", errno);
        return 1;
    }

    pthread_t th;
    producer_arg_t parg = { "uart says hi", 100 };
    pthread_create(&th, NULL, producer_thread, &parg);

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    int ret = vfs_select(fd + 1, &rfds, NULL, NULL, NULL);
    pthread_join(th, NULL);
    printf("uart: select returned %d, fd ready=%d\n", ret, FD_ISSET(fd, &rfds) ? 1 : 0);

    char ubuf[32] = { 0 };
    n = vfs_read(fd, ubuf, sizeof(ubuf) - 1);
    printf("uart: read %zd bytes: \"%s\"\n", n, ubuf);
    vfs_close(fd);

    /* --- exercise select on the socket fds (timeout path) --- */
    FD_ZERO(&rfds);
    FD_SET(30, &rfds);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 50 * 1000 };
    ret = vfs_select(31, &rfds, NULL, NULL, &tv);
    printf("socket: select(50ms timeout) returned %d\n", ret);

    vfs_dump_fds(stdout);

    if (HOOK(sem_destroy) && s_socket_sem) {
        HOOK(sem_destroy)(s_socket_sem);
    }
    vfs_unregister("/dev/uart0");
    vfs_unregister_fs("/ram");
    vfs_unregister_with_id(2);

    printf("example finished OK\n");
    return 0;
}
