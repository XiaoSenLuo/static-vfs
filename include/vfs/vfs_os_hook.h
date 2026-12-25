/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "vfs/vfs_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Waiting forever constant for vfs_os_hook_t::sem_take.
 */
#define VFS_OS_WAIT_FOREVER ((uint32_t) -1)

typedef enum {
    VFS_LOG_ERR,
    VFS_LOG_WARN,
    VFS_LOG_INFO,
    VFS_LOG_DEBUG,
} vfs_log_level_t;

/**
 * @brief OS abstraction provided by the integrator ("os hooks").
 *
 * static-vfs never touches an RTOS directly: every blocking or critical
 * section operation is routed through this table. All callbacks may be NULL
 * unless noted:
 *  - mutex_* must be provided whenever the library runs in a multi-threaded
 *    environment (recommended always). If they are NULL the library runs
 *    lock-free and is not thread-safe.
 *  - sem_* are required for vfs_select() without a socket driver.
 *  - sem_give_from_isr is required if vfs_select_triggered_isr() is used.
 *  - irq_lock/irq_unlock are required to use eventfds with EFD_SUPPORT_ISR.
 *  - in_isr/yield_from_isr are required to write eventfds from an ISR.
 *  - debugger_attached enables semihosting support.
 *  - log enables diagnostics; NULL means silent.
 *
 * All callbacks are called from normal task context unless marked ISR.
 */
typedef struct {
    /** Create a (recursion-safe is NOT required) mutex. Return NULL on failure. */
    void *(*mutex_create)(void);
    /** Lock the mutex. Must not fail. */
    void (*mutex_lock)(void *mutex);
    /** Unlock the mutex. */
    void (*mutex_unlock)(void *mutex);
    /** Destroy the mutex. */
    void (*mutex_destroy)(void *mutex);

    /** Create a binary (counting max 1) semaphore, initially empty. Return NULL on failure. */
    void *(*sem_create)(void);
    /** Destroy the semaphore. */
    void (*sem_destroy)(void *sem);
    /** Take the semaphore; return true if taken, false on timeout (milliseconds). */
    bool (*sem_take)(void *sem, uint32_t timeout_ms);
    /** Give the semaphore from task context. */
    void (*sem_give)(void *sem);
    /** Give the semaphore from ISR context; set *hp_task_woken if a higher-priority task woke. */
    void (*sem_give_from_isr)(void *sem, bool *hp_task_woken);

    /** Enter a critical section (disable interrupts or equivalent). Return an opaque key. */
    uintptr_t (*irq_lock)(void);
    /** Exit the critical section using the key returned by irq_lock. */
    void (*irq_unlock)(uintptr_t key);

    /** Return true when running in interrupt context (used to route eventfd writes). */
    bool (*in_isr)(void);
    /** Request context switch after an ISR (optional). */
    void (*yield_from_isr)(void);

    /** Return true when a debugger/semihosting host is attached (optional). */
    bool (*debugger_attached)(void);

    /** Log output (optional). printf-style; implementor must be varargs-safe. */
    void (*log)(vfs_log_level_t level, const char *tag, const char *fmt, ...);
} vfs_os_hook_t;

/**
 * @brief Install the OS hook table. Must be called before vfs_init().
 *
 * @return VFS_OK on success, VFS_ERR_INVALID_STATE if hooks are already
 *         installed.
 */
vfs_err_t vfs_os_install_hooks(const vfs_os_hook_t *hooks);

#ifdef __cplusplus
}
#endif
