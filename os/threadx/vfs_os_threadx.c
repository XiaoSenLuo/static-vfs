/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * ThreadX implementation of the static-vfs os hooks.
 *
 * ThreadX ticks are used directly as milliseconds; define
 * TX_TIMER_TICKS_PER_SECOND accordingly (1000 for a 1 ms tick) or adapt
 * threadx_sem_take() to convert.
 *
 * Mutexes and semaphores live in static control-block pools; no byte is
 * allocated from the ThreadX block/byte pools.
 */
#include <tx_api.h>
#include <stdbool.h>
#include <stdint.h>

#include "vfs/vfs_config.h"
#include "vfs/vfs_os_hook.h"

#ifndef VFS_OS_THREADX_MAX_MUTEXES
#define VFS_OS_THREADX_MAX_MUTEXES 16
#endif

#ifndef VFS_OS_THREADX_MAX_SEMS
#define VFS_OS_THREADX_MAX_SEMS 16
#endif

typedef struct {
    TX_MUTEX obj;
    bool used;
} tx_mutex_slot_t;

typedef struct {
    TX_SEMAPHORE obj;
    bool used;
} tx_sem_slot_t;

static tx_mutex_slot_t s_mutex_pool[VFS_OS_THREADX_MAX_MUTEXES];
static tx_sem_slot_t s_sem_pool[VFS_OS_THREADX_MAX_SEMS];

static void *txos_mutex_create(void)
{
    for (int i = 0; i < VFS_OS_THREADX_MAX_MUTEXES; i++) {
        if (!s_mutex_pool[i].used) {
            if (tx_mutex_create(&s_mutex_pool[i].obj, "vfs_mutex", TX_INHERIT) == TX_SUCCESS) {
                s_mutex_pool[i].used = true;
                return &s_mutex_pool[i].obj;
            }
            return NULL;
        }
    }
    return NULL;
}

static void txos_mutex_lock(void *m)
{
    (void) tx_mutex_get((TX_MUTEX *) m, TX_WAIT_FOREVER);
}

static void txos_mutex_unlock(void *m)
{
    (void) tx_mutex_put((TX_MUTEX *) m);
}

static void txos_mutex_destroy(void *m)
{
    tx_mutex_delete((TX_MUTEX *) m);
    for (int i = 0; i < VFS_OS_THREADX_MAX_MUTEXES; i++) {
        if (m == (void *) &s_mutex_pool[i].obj) {
            s_mutex_pool[i].used = false;
            break;
        }
    }
}

static void *txos_sem_create(void)
{
    for (int i = 0; i < VFS_OS_THREADX_MAX_SEMS; i++) {
        if (!s_sem_pool[i].used) {
            if (tx_semaphore_create(&s_sem_pool[i].obj, "vfs_sem", 0) == TX_SUCCESS) {
                s_sem_pool[i].used = true;
                return &s_sem_pool[i].obj;
            }
            return NULL;
        }
    }
    return NULL;
}

static void txos_sem_destroy(void *s)
{
    tx_semaphore_delete((TX_SEMAPHORE *) s);
    for (int i = 0; i < VFS_OS_THREADX_MAX_SEMS; i++) {
        if (s == (void *) &s_sem_pool[i].obj) {
            s_sem_pool[i].used = false;
            break;
        }
    }
}

static bool txos_sem_take(void *s, uint32_t timeout_ms)
{
    ULONG ticks = (timeout_ms == VFS_OS_WAIT_FOREVER) ? TX_WAIT_FOREVER : (ULONG) timeout_ms;
    /* Round up to at least one tick for non-zero timeouts. */
    if (timeout_ms != VFS_OS_WAIT_FOREVER && timeout_ms != 0 && ticks == 0) {
        ticks = 1;
    }
    return tx_semaphore_get((TX_SEMAPHORE *) s, ticks) == TX_SUCCESS;
}

static void txos_sem_give(void *s)
{
    (void) tx_semaphore_put((TX_SEMAPHORE *) s);
}

static void txos_sem_give_from_isr(void *s, bool *hp_task_woken)
{
    if (tx_semaphore_put((TX_SEMAPHORE *) s) == TX_SUCCESS) {
        /* ThreadX preemption happens at ISR exit; report that a thread may
         * have been woken so the caller can request the context switch. */
        if (hp_task_woken) {
            *hp_task_woken = true;
        }
    }
}

static uintptr_t txos_irq_lock(void)
{
    return (uintptr_t) tx_interrupt_control(TX_INT_DISABLE);
}

static void txos_irq_unlock(uintptr_t key)
{
    (void) tx_interrupt_control((UINT) key);
}

static bool txos_in_isr(void)
{
    /* tx_thread_identify() returns TX_NULL when running outside any thread,
     * i.e. in ISR or system initialization context. */
    return tx_thread_identify() == TX_NULL;
}

static void txos_yield_from_isr(void)
{
    /* ThreadX performs preemption when the ISR returns via
     * _tx_thread_context_restore; nothing to call here. */
}

static bool txos_debugger_attached(void)
{
    return false;
}

static void txos_log(vfs_log_level_t level, const char *tag, const char *fmt, ...)
{
    (void) level;
    (void) tag;
    (void) fmt;
    /* Wire to your logging facility; kept silent in the reference. */
}

const vfs_os_hook_t *vfs_os_hooks_threadx(void)
{
    static const vfs_os_hook_t hooks = {
        .mutex_create = txos_mutex_create,
        .mutex_lock = txos_mutex_lock,
        .mutex_unlock = txos_mutex_unlock,
        .mutex_destroy = txos_mutex_destroy,
        .sem_create = txos_sem_create,
        .sem_destroy = txos_sem_destroy,
        .sem_take = txos_sem_take,
        .sem_give = txos_sem_give,
        .sem_give_from_isr = txos_sem_give_from_isr,
        .irq_lock = txos_irq_lock,
        .irq_unlock = txos_irq_unlock,
        .in_isr = txos_in_isr,
        .yield_from_isr = txos_yield_from_isr,
        .debugger_attached = txos_debugger_attached,
        .log = txos_log,
    };
    return &hooks;
}
