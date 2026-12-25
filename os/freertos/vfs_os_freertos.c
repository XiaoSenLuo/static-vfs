/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * FreeRTOS implementation of the static-vfs os hooks. Adapt the marked
 * spots if your port lacks xPortCanYield(); everything else is portable
 * across FreeRTOS kernels >= 9.
 *
 * Mutexes and semaphores are allocated from static pools (heap_ APIs are
 * not used), matching the no-dynamic-memory philosophy of the library.
 */
#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>
#include "vfs/vfs_config.h"
#include "vfs/vfs_os_hook.h"

#ifndef VFS_OS_FREERTOS_MAX_MUTEXES
#define VFS_OS_FREERTOS_MAX_MUTEXES 16
#endif

#ifndef VFS_OS_FREERTOS_MAX_SEMS
#define VFS_OS_FREERTOS_MAX_SEMS 16
#endif

typedef struct {
    StaticSemaphore_t storage;
    bool used;
} fr_mutex_slot_t;

typedef struct {
    StaticSemaphore_t storage;
    bool used;
} fr_sem_slot_t;

static fr_mutex_slot_t s_mutex_pool[VFS_OS_FREERTOS_MAX_MUTEXES];
static fr_sem_slot_t s_sem_pool[VFS_OS_FREERTOS_MAX_SEMS];

static SemaphoreHandle_t pool_alloc_mutex(void)
{
    for (int i = 0; i < VFS_OS_FREERTOS_MAX_MUTEXES; i++) {
        if (!s_mutex_pool[i].used) {
            SemaphoreHandle_t h = xSemaphoreCreateMutexStatic(&s_mutex_pool[i].storage);
            if (h != NULL) {
                s_mutex_pool[i].used = true;
            }
            return h;
        }
    }
    return NULL;
}

static SemaphoreHandle_t pool_alloc_sem(void)
{
    for (int i = 0; i < VFS_OS_FREERTOS_MAX_SEMS; i++) {
        if (!s_sem_pool[i].used) {
            SemaphoreHandle_t h = xSemaphoreCreateBinaryStatic(&s_sem_pool[i].storage);
            if (h != NULL) {
                s_sem_pool[i].used = true;
            }
            return h;
        }
    }
    return NULL;
}

static void pool_free_mutex(void *h)
{
    for (int i = 0; i < VFS_OS_FREERTOS_MAX_MUTEXES; i++) {
        if (h == (void *) &s_mutex_pool[i].storage) {
            vSemaphoreDelete((SemaphoreHandle_t) h);
            s_mutex_pool[i].used = false;
            return;
        }
    }
}

static void pool_free_sem(void *h)
{
    for (int i = 0; i < VFS_OS_FREERTOS_MAX_SEMS; i++) {
        if (h == (void *) &s_sem_pool[i].storage) {
            vSemaphoreDelete((SemaphoreHandle_t) h);
            s_sem_pool[i].used = false;
            return;
        }
    }
}

static void *fr_mutex_create(void)
{
    return pool_alloc_mutex();
}

static void fr_mutex_lock(void *m)
{
    xSemaphoreTake((SemaphoreHandle_t) m, portMAX_DELAY);
}

static void fr_mutex_unlock(void *m)
{
    xSemaphoreGive((SemaphoreHandle_t) m);
}

static void fr_mutex_destroy(void *m)
{
    pool_free_mutex(m);
}

static void *fr_sem_create(void)
{
    return pool_alloc_sem();
}

static void fr_sem_destroy(void *s)
{
    pool_free_sem(s);
}

static bool fr_sem_take(void *s, uint32_t timeout_ms)
{
    TickType_t ticks;
    if (timeout_ms == VFS_OS_WAIT_FOREVER) {
        ticks = portMAX_DELAY;
    } else {
        /* Round up to whole ticks and add one so the wait is at least the
         * requested time, mirroring the original VFS behavior. */
        ticks = (TickType_t) timeout_ms;
        if (ticks % portTICK_PERIOD_MS == 0) {
            ticks = ticks / portTICK_PERIOD_MS;
        } else {
            ticks = ticks / portTICK_PERIOD_MS + 1;
        }
        ticks += 1;
    }
    return xSemaphoreTake((SemaphoreHandle_t) s, ticks) == pdTRUE;
}

static void fr_sem_give(void *s)
{
    xSemaphoreGive((SemaphoreHandle_t) s);
}

static void fr_sem_give_from_isr(void *s, bool *hp_task_woken)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t) s, &woken);
    *hp_task_woken = (woken == pdTRUE);
}

/* Works on ports where taskENTER_CRITICAL is usable from both task and
 * ISR context (e.g. ESP ports with portMUX). For Cortex-M ports replace
 * with a BASEPRI raise/get-key pair. One shared spinlock for all users. */
static portMUX_TYPE s_vfs_spinlock = portMUX_INITIALIZER_UNLOCKED;

static uintptr_t fr_irq_lock(void)
{
    taskENTER_CRITICAL(&s_vfs_spinlock);
    return 1;
}

static void fr_irq_unlock(uintptr_t key)
{
    (void) key;
    taskEXIT_CRITICAL(&s_vfs_spinlock);
}

static bool fr_in_isr(void)
{
    /* ESP-style ports provide xPortCanYield(); adapt for other ports,
     * e.g. __get_IPSR() != 0 on Cortex-M. */
    return !xPortCanYield();
}

static void fr_yield_from_isr(void)
{
    portYIELD_FROM_ISR(pdTRUE);
}

static bool fr_debugger_attached(void)
{
    /* Platform specific (e.g. reading a debug module register); default to
     * "not attached" so semihosting calls fail fast with EIO. */
    return false;
}

static void fr_log(vfs_log_level_t level, const char *tag, const char *fmt, ...)
{
    (void) level;
    (void) tag;
    (void) fmt;
    /* Wire to your logging facility (ESP-IDF: esp_log_writev). Kept silent
     * in the reference implementation. */
}

const vfs_os_hook_t *vfs_os_hooks_freertos(void)
{
    static const vfs_os_hook_t hooks = {
        .mutex_create = fr_mutex_create,
        .mutex_lock = fr_mutex_lock,
        .mutex_unlock = fr_mutex_unlock,
        .mutex_destroy = fr_mutex_destroy,
        .sem_create = fr_sem_create,
        .sem_destroy = fr_sem_destroy,
        .sem_take = fr_sem_take,
        .sem_give = fr_sem_give,
        .sem_give_from_isr = fr_sem_give_from_isr,
        .irq_lock = fr_irq_lock,
        .irq_unlock = fr_irq_unlock,
        .in_isr = fr_in_isr,
        .yield_from_isr = fr_yield_from_isr,
        .debugger_attached = fr_debugger_attached,
        .log = fr_log,
    };
    return &hooks;
}
