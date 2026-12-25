/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * POSIX (pthreads) implementation of the static-vfs os hooks. Works on
 * Linux, macOS and Windows/MinGW-w64 with winpthreads; used by the test
 * suite and as a template for other integrations.
 *
 * Like the library itself, this file never calls malloc: mutexes and
 * semaphores come from fixed static arrays guarded by a statically
 * initialized pool mutex.
 */
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "vfs/vfs_config.h"
#include "vfs/vfs_os_hook.h"

#ifndef VFS_OS_POSIX_MAX_MUTEXES
#define VFS_OS_POSIX_MAX_MUTEXES 16
#endif

#ifndef VFS_OS_POSIX_MAX_SEMS
#define VFS_OS_POSIX_MAX_SEMS 16
#endif

typedef struct {
    pthread_mutex_t mtx;
    pthread_cond_t cond;
    bool signaled; /* binary semaphore state */
} posix_sem_t;

typedef struct {
    pthread_mutex_t obj;
    bool used;
} posix_mutex_slot_t;

typedef struct {
    posix_sem_t obj;
    bool used;
} posix_sem_slot_t;

static posix_mutex_slot_t s_mutex_pool[VFS_OS_POSIX_MAX_MUTEXES];
static posix_sem_slot_t s_sem_pool[VFS_OS_POSIX_MAX_SEMS];
static pthread_mutex_t s_pool_guard = PTHREAD_MUTEX_INITIALIZER;

static void *posix_mutex_create(void)
{
    pthread_mutex_lock(&s_pool_guard);
    for (int i = 0; i < VFS_OS_POSIX_MAX_MUTEXES; i++) {
        if (!s_mutex_pool[i].used) {
            s_mutex_pool[i].used = true;
            pthread_mutex_unlock(&s_pool_guard);
            if (pthread_mutex_init(&s_mutex_pool[i].obj, NULL) != 0) {
                pthread_mutex_lock(&s_pool_guard);
                s_mutex_pool[i].used = false;
                pthread_mutex_unlock(&s_pool_guard);
                return NULL;
            }
            return &s_mutex_pool[i].obj;
        }
    }
    pthread_mutex_unlock(&s_pool_guard);
    return NULL;
}

static void posix_mutex_lock(void *m)
{
    pthread_mutex_lock((pthread_mutex_t *) m);
}

static void posix_mutex_unlock(void *m)
{
    pthread_mutex_unlock((pthread_mutex_t *) m);
}

static void posix_mutex_destroy(void *m)
{
    pthread_mutex_destroy((pthread_mutex_t *) m);
    pthread_mutex_lock(&s_pool_guard);
    for (int i = 0; i < VFS_OS_POSIX_MAX_MUTEXES; i++) {
        if (m == (void *) &s_mutex_pool[i].obj) {
            s_mutex_pool[i].used = false;
            break;
        }
    }
    pthread_mutex_unlock(&s_pool_guard);
}

static void *posix_sem_create(void)
{
    pthread_mutex_lock(&s_pool_guard);
    for (int i = 0; i < VFS_OS_POSIX_MAX_SEMS; i++) {
        if (!s_sem_pool[i].used) {
            s_sem_pool[i].used = true;
            pthread_mutex_unlock(&s_pool_guard);

            posix_sem_t *s = &s_sem_pool[i].obj;
            if (pthread_mutex_init(&s->mtx, NULL) != 0 ||
                pthread_cond_init(&s->cond, NULL) != 0) {
                pthread_mutex_destroy(&s->mtx);
                pthread_cond_destroy(&s->cond);
                pthread_mutex_lock(&s_pool_guard);
                s_sem_pool[i].used = false;
                pthread_mutex_unlock(&s_pool_guard);
                return NULL;
            }
            s->signaled = false;
            return s;
        }
    }
    pthread_mutex_unlock(&s_pool_guard);
    return NULL;
}

static void posix_sem_destroy(void *p)
{
    posix_sem_t *s = (posix_sem_t *) p;
    pthread_mutex_destroy(&s->mtx);
    pthread_cond_destroy(&s->cond);
    pthread_mutex_lock(&s_pool_guard);
    for (int i = 0; i < VFS_OS_POSIX_MAX_SEMS; i++) {
        if (s == &s_sem_pool[i].obj) {
            s_sem_pool[i].used = false;
            break;
        }
    }
    pthread_mutex_unlock(&s_pool_guard);
}

static bool posix_sem_take(void *p, uint32_t timeout_ms)
{
    posix_sem_t *s = (posix_sem_t *) p;
    bool taken = false;

    pthread_mutex_lock(&s->mtx);
    if (s->signaled) {
        s->signaled = false;
        taken = true;
        pthread_mutex_unlock(&s->mtx);
        return taken;
    }
    if (timeout_ms == VFS_OS_WAIT_FOREVER) {
        /* winpthreads' blocking pthread_cond_wait is unreliable for cond
         * objects that were destroyed and re-created (pool reuse); wait in
         * bounded slices instead. */
        for (;;) {
            struct timespec abstime;
            clock_gettime(CLOCK_REALTIME, &abstime);
            abstime.tv_sec += 1; /* 1 s slice */
            int rc;
            do {
                rc = pthread_cond_timedwait(&s->cond, &s->mtx, &abstime);
            } while (rc == 0 && !s->signaled);
            if (s->signaled) {
                s->signaled = false;
                taken = true;
                break;
            }
            if (rc != 0 && rc != EINTR) {
                /* slice timed out; loop around and wait again */
                continue;
            }
        }
    } else {
        struct timespec abstime;
        clock_gettime(CLOCK_REALTIME, &abstime);
        abstime.tv_sec += timeout_ms / 1000u;
        abstime.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
        if (abstime.tv_nsec >= 1000000000L) {
            abstime.tv_sec += 1;
            abstime.tv_nsec -= 1000000000L;
        }
        int rc;
        do {
            rc = pthread_cond_timedwait(&s->cond, &s->mtx, &abstime);
        } while (rc == 0 && !s->signaled);
        if (s->signaled) {
            s->signaled = false;
            taken = true;
        }
    }
    pthread_mutex_unlock(&s->mtx);
    return taken;
}

static void posix_sem_give(void *p)
{
    posix_sem_t *s = (posix_sem_t *) p;
    pthread_mutex_lock(&s->mtx);
    s->signaled = true;
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mtx);
}

static void posix_sem_give_from_isr(void *p, bool *hp_task_woken)
{
    (void) hp_task_woken; /* no real ISRs on POSIX; woken tracking is N/A */
    posix_sem_give(p);
}

static uintptr_t posix_irq_lock(void)
{
    /* No interrupts on the host; nothing to disable. Return a dummy key. */
    return 0;
}

static void posix_irq_unlock(uintptr_t key)
{
    (void) key;
}

static bool posix_in_isr(void)
{
    return false;
}

static bool posix_debugger_attached(void)
{
    return false;
}

static const char *level_name(vfs_log_level_t level)
{
    switch (level) {
    case VFS_LOG_ERR:   return "E";
    case VFS_LOG_WARN:  return "W";
    case VFS_LOG_INFO:  return "I";
    default:            return "D";
    }
}

static void posix_log(vfs_log_level_t level, const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[%s] %s: ", level_name(level), tag ? tag : "vfs");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

const vfs_os_hook_t *vfs_os_hooks_posix(void)
{
    static const vfs_os_hook_t hooks = {
        .mutex_create = posix_mutex_create,
        .mutex_lock = posix_mutex_lock,
        .mutex_unlock = posix_mutex_unlock,
        .mutex_destroy = posix_mutex_destroy,
        .sem_create = posix_sem_create,
        .sem_destroy = posix_sem_destroy,
        .sem_take = posix_sem_take,
        .sem_give = posix_sem_give,
        .sem_give_from_isr = posix_sem_give_from_isr,
        .irq_lock = posix_irq_lock,
        .irq_unlock = posix_irq_unlock,
        .in_isr = posix_in_isr,
        .yield_from_isr = NULL,
        .debugger_attached = posix_debugger_attached,
        .log = posix_log,
    };
    return &hooks;
}
