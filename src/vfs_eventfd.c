/*
 * SPDX-FileCopyrightText: 2021-2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/vfs_eventfd.c:
 * - the heap-allocated event array is now a static table clamped to
 *   VFS_EVENTFD_MAX_FDS
 * - per-select malloc of event_select_args_t replaced by a static pool
 * - FreeRTOS recursive locks + portMUX spinlocks replaced by one global
 *   os-hook mutex plus irq_lock/irq_unlock critical sections for
 *   EFD_SUPPORT_ISR fds
 * - eventfd() renamed to vfs_eventfd() to avoid clashing with host libc
 */

#include "vfs/vfs_eventfd.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#include "vfs/vfs.h"
#include "vfs/vfs_ops.h"
#include "vfs_os_priv.h"
#include "vfs_pool.h"

#define FD_INVALID -1
#define FD_PENDING_SELECT -2

/*
 * About the event_select_args_t linked list
 *
 * Each event_select_args_t structure records a pending select from a select call
 * on a file descriptor.
 *
 * For each select() call, we form a linked list in end_select_args containing
 * all the pending selects in this select call.
 *
 * For each file descriptor, we form a double linked list in event_context_t::select_args.
 * This list contains all the pending selects on this file descriptor from
 * different select() calls.
 *
 */
typedef struct event_select_args_t {
    int                         fd;
    fd_set                      *read_fds;
    fd_set                      *error_fds;
    vfs_select_sem_t            signal_sem;
    // linked list node in event_context_t::select_args
    struct event_select_args_t  *prev_in_fd;
    struct event_select_args_t  *next_in_fd;
    // linked list node in end_select_arg
    struct event_select_args_t  *next_in_args;
} event_select_args_t;

typedef struct {
    int                     fd;
    bool                    support_isr;
    volatile bool           is_set;
    volatile uint64_t       value;
    // a double-linked list for all pending select args with this fd
    event_select_args_t     *select_args;
} event_context_t;

VFS_POOL_DECLARE(s_evt_args, event_select_args_t, VFS_EVENTFD_SELECT_ARGS_MAX)

static event_context_t s_events[VFS_EVENTFD_MAX_FDS];
static size_t s_event_size;
static vfs_id_t s_eventfd_vfs_id = -1;
static void *s_efd_lock; /* one global mutex protecting all event contexts */

static void trigger_select_for_event(event_context_t *event)
{
    event_select_args_t *select_args = event->select_args;
    while (select_args != NULL) {
        vfs_select_triggered(select_args->signal_sem);
        select_args = select_args->next_in_fd;
    }
}

static void trigger_select_for_event_isr(event_context_t *event, bool *task_woken)
{
    event_select_args_t *select_args = event->select_args;
    while (select_args != NULL) {
        bool local_woken = false;
        vfs_select_triggered_isr(select_args->signal_sem, &local_woken);
        *task_woken = (local_woken || *task_woken);
        select_args = select_args->next_in_fd;
    }
}

#ifdef VFS_SUPPORT_SELECT
static vfs_err_t event_start_select(int                  nfds,
                                    fd_set              *readfds,
                                    fd_set              *writefds,
                                    fd_set              *exceptfds,
                                    vfs_select_sem_t    signal_sem,
                                    void               **end_select_args)
{
    vfs_err_t error = VFS_OK;
    bool should_trigger = false;
    nfds = nfds < (int) s_event_size ? nfds : (int) s_event_size;
    event_select_args_t *select_args_list = NULL;

    // FIXME: end_select_args should be a list to all select args

    vfs_os_mutex_lock(s_efd_lock);

    for (int i = 0; i < nfds; i++) {
        if (s_events[i].fd == i && (FD_ISSET(i, readfds) || FD_ISSET(i, writefds) || FD_ISSET(i, exceptfds))) {
            event_select_args_t *event_select_args = s_evt_args_alloc();
            if (!event_select_args) {
                vfs_os_mutex_unlock(s_efd_lock);
                return VFS_ERR_NO_MEM;
            }
            if (s_events[i].support_isr) {
                vfs_os_irq_lock();
            }

            event_select_args->fd = i;
            event_select_args->signal_sem = signal_sem;

            if (FD_ISSET(i, exceptfds)) {
                FD_CLR(i, exceptfds);
                event_select_args->error_fds = exceptfds;
            } else {
                event_select_args->error_fds = NULL;
            }
            FD_CLR(i, exceptfds);
            // event fds are always writable
            if (FD_ISSET(i, writefds)) {
                should_trigger = true;
            }
            if (FD_ISSET(i, readfds)) {
                event_select_args->read_fds = readfds;
                if (s_events[i].is_set) {
                    should_trigger = true;
                } else {
                    FD_CLR(i, readfds);
                }
            } else {
                event_select_args->read_fds = NULL;
            }
            event_select_args->prev_in_fd = NULL;
            event_select_args->next_in_fd = s_events[i].select_args;
            if (s_events[i].select_args) {
                s_events[i].select_args->prev_in_fd = event_select_args;
            }
            event_select_args->next_in_args = select_args_list;
            select_args_list = event_select_args;
            s_events[i].select_args = event_select_args;

            if (s_events[i].support_isr) {
                vfs_os_irq_unlock(0);
            }
        }
    }

    vfs_os_mutex_unlock(s_efd_lock);

    *end_select_args = select_args_list;

    if (should_trigger) {
        vfs_select_triggered(signal_sem);
    }

    return error;
}

static vfs_err_t event_end_select(void *end_select_args)
{
    event_select_args_t *select_args = (event_select_args_t *)end_select_args;

    vfs_os_mutex_lock(s_efd_lock);

    while (select_args != NULL) {
        event_context_t *event = &s_events[select_args->fd];

        if (event->support_isr) {
            vfs_os_irq_lock();
        }

        if (event->fd != select_args->fd) { // already closed
            if (select_args->error_fds) {
                FD_SET(select_args->fd, select_args->error_fds);
            }
        } else {
            if (select_args->read_fds && event->is_set) {
                FD_SET(select_args->fd, select_args->read_fds);
            }
        }

        event_select_args_t *prev_in_fd = select_args->prev_in_fd;
        event_select_args_t *next_in_fd = select_args->next_in_fd;
        event_select_args_t *next_in_args = select_args->next_in_args;
        if (prev_in_fd != NULL) {
            prev_in_fd->next_in_fd = next_in_fd;
        } else {
            event->select_args = next_in_fd;
        }
        if (next_in_fd != NULL) {
            next_in_fd->prev_in_fd = prev_in_fd;
        }
        if (prev_in_fd == NULL && next_in_fd == NULL) { // The last pending select
            if (event->fd == FD_PENDING_SELECT) {
                event->fd = FD_INVALID;
            }
        }

        if (event->support_isr) {
            vfs_os_irq_unlock(0);
        }

        s_evt_args_free(select_args);
        select_args = next_in_args;
    }

    vfs_os_mutex_unlock(s_efd_lock);

    return VFS_OK;
}
#endif // VFS_SUPPORT_SELECT

static ssize_t signal_event_fd_from_isr(int fd, const void *data, size_t size)
{
    bool task_woken = false;
    const uint64_t *val = (const uint64_t *)data;
    ssize_t ret = size;

    uintptr_t key = vfs_os_irq_lock();

    if (s_events[fd].fd == fd) {
        s_events[fd].is_set = true;
        s_events[fd].value += *val;
        trigger_select_for_event_isr(&s_events[fd], &task_woken);
    } else {
        errno = EBADF;
        ret = -1;
    }

    vfs_os_irq_unlock(key);

    if (task_woken) {
        vfs_os_yield_from_isr();
    }
    return ret;
}

static ssize_t event_write(int fd, const void *data, size_t size)
{
    ssize_t ret = -1;

    if (fd >= (int) s_event_size || data == NULL || size != sizeof(uint64_t)) {
        errno = EINVAL;
        return ret;
    }

    if (vfs_os_in_isr()) {
        ret = signal_event_fd_from_isr(fd, data, size);
    } else {
        const uint64_t *val = (const uint64_t *)data;

        vfs_os_mutex_lock(s_efd_lock);
        if (s_events[fd].support_isr) {
            vfs_os_irq_lock();
        }

        if (s_events[fd].fd == fd) {
            s_events[fd].is_set = true;
            s_events[fd].value += *val;
            ret = size;
            trigger_select_for_event(&s_events[fd]);
        } else {
            errno = EBADF;
            ret = -1;
        }

        if (s_events[fd].support_isr) {
            vfs_os_irq_unlock(0);
        }
        vfs_os_mutex_unlock(s_efd_lock);
    }
    return ret;
}

static ssize_t event_read(int fd, void *data, size_t size)
{
    ssize_t ret = -1;

    if (fd >= (int) s_event_size || data == NULL || size != sizeof(uint64_t)) {
        errno = EINVAL;
        return ret;
    }

    uint64_t *val = (uint64_t *)data;

    vfs_os_mutex_lock(s_efd_lock);
    if (s_events[fd].support_isr) {
        vfs_os_irq_lock();
    }

    if (s_events[fd].fd == fd) {
        *val = s_events[fd].value;
        s_events[fd].is_set = false;
        ret = size;
        s_events[fd].value = 0;
    } else {
        errno = EBADF;
        ret = -1;
    }

    if (s_events[fd].support_isr) {
        vfs_os_irq_unlock(0);
    }
    vfs_os_mutex_unlock(s_efd_lock);

    return ret;
}

static int event_close(int fd)
{
    int ret = -1;

    if (fd >= (int) s_event_size) {
        errno = EINVAL;
        return ret;
    }

    vfs_os_mutex_lock(s_efd_lock);
    if (s_events[fd].fd == fd) {
        if (s_events[fd].support_isr) {
            vfs_os_irq_lock();
        }
        if (s_events[fd].select_args == NULL) {
            s_events[fd].fd = FD_INVALID;
        } else {
            s_events[fd].fd = FD_PENDING_SELECT;
            trigger_select_for_event(&s_events[fd]);
        }
        s_events[fd].value = 0;
        if (s_events[fd].support_isr) {
            vfs_os_irq_unlock(0);
        }
        ret = 0;
    } else {
        errno = EBADF;
    }
    vfs_os_mutex_unlock(s_efd_lock);

    return ret;
}

vfs_err_t vfs_eventfd_register(const vfs_eventfd_config_t *config)
{
    if (config == NULL || config->max_fds >= MAX_FDS) {
        return VFS_ERR_INVALID_ARG;
    }
    if (s_eventfd_vfs_id != -1) {
        return VFS_ERR_INVALID_STATE;
    }

    s_event_size = config->max_fds;
    if (s_event_size > VFS_EVENTFD_MAX_FDS) {
        s_event_size = VFS_EVENTFD_MAX_FDS;
    }
    memset(s_events, 0, sizeof(s_events));
    for (size_t i = 0; i < s_event_size; i++) {
        s_events[i].fd = FD_INVALID;
    }

    s_efd_lock = (g_vfs_os && g_vfs_os->mutex_create) ? g_vfs_os->mutex_create() : NULL;

    vfs_ops_t vfs = {
        .flags        = VFS_FLAG_DEFAULT,
        .write        = &event_write,
        .close        = &event_close,
        .read         = &event_read,
#ifdef VFS_SUPPORT_SELECT
        .start_select = &event_start_select,
        .end_select   = &event_end_select,
#endif
    };
    return vfs_register_with_id(&vfs, NULL, &s_eventfd_vfs_id);
}

vfs_err_t vfs_eventfd_unregister(void)
{
    if (s_eventfd_vfs_id == -1) {
        return VFS_ERR_INVALID_STATE;
    }
    vfs_err_t error = vfs_unregister_with_id(s_eventfd_vfs_id);
    if (error == VFS_OK) {
        s_eventfd_vfs_id = -1;
        s_event_size = 0;
    }
    if (s_efd_lock && g_vfs_os && g_vfs_os->mutex_destroy) {
        g_vfs_os->mutex_destroy(s_efd_lock);
    }
    s_efd_lock = NULL;
    return error;
}

int vfs_eventfd(unsigned int initval, int flags)
{
    int fd = FD_INVALID;
    int global_fd = FD_INVALID;
    vfs_err_t error = VFS_ERR_NO_MEM; /* stays NO_MEM if no free slot is found */

    if ((flags & (~EFD_SUPPORT_ISR)) != 0) {
        errno = EINVAL;
        return FD_INVALID;
    }
    if (s_eventfd_vfs_id == -1) {
        errno = EACCES;
        return FD_INVALID;
    }

    vfs_os_mutex_lock(s_efd_lock);

    for (size_t i = 0; i < s_event_size; i++) {
        if (s_events[i].fd == FD_INVALID) {

            error = vfs_register_fd_with_local_fd(s_eventfd_vfs_id, i, /*permanent=*/false, &global_fd);
            if (error != VFS_OK) {
                break;
            }

            bool support_isr = flags & EFD_SUPPORT_ISR;
            fd = i;
            s_events[i].fd = i;
            s_events[i].support_isr = support_isr;
            s_events[i].is_set = false;
            s_events[i].value = initval;
            s_events[i].select_args = NULL;
            break;
        }
    }

    vfs_os_mutex_unlock(s_efd_lock);

    switch (error) {
    case VFS_OK:
        fd = global_fd;
        break;
    case VFS_ERR_NO_MEM:
        errno = ENOMEM;
        break;
    case VFS_ERR_INVALID_ARG:
        errno = EINVAL;
        break;
    default:
        errno = EIO;
        break;
    }

    return fd;
}
