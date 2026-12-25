/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Internal glue between the library and the installed os hooks. Not installed.
 */
#pragma once

#include <stddef.h>
#include "vfs/vfs_os_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Hook table installed via vfs_os_install_hooks(); NULL until then. */
extern const vfs_os_hook_t *g_vfs_os;

static inline void vfs_os_mutex_lock(void *m)
{
    if (m && g_vfs_os && g_vfs_os->mutex_lock) {
        g_vfs_os->mutex_lock(m);
    }
}

static inline void vfs_os_mutex_unlock(void *m)
{
    if (m && g_vfs_os && g_vfs_os->mutex_unlock) {
        g_vfs_os->mutex_unlock(m);
    }
}

static inline uintptr_t vfs_os_irq_lock(void)
{
    if (g_vfs_os && g_vfs_os->irq_lock) {
        return g_vfs_os->irq_lock();
    }
    return 0;
}

static inline void vfs_os_irq_unlock(uintptr_t key)
{
    if (g_vfs_os && g_vfs_os->irq_unlock) {
        g_vfs_os->irq_unlock(key);
    }
}

static inline bool vfs_os_in_isr(void)
{
    return g_vfs_os && g_vfs_os->in_isr ? g_vfs_os->in_isr() : false;
}

static inline void vfs_os_yield_from_isr(void)
{
    if (g_vfs_os && g_vfs_os->yield_from_isr) {
        g_vfs_os->yield_from_isr();
    }
}

static inline bool vfs_os_debugger_attached(void)
{
    return g_vfs_os && g_vfs_os->debugger_attached ? g_vfs_os->debugger_attached() : false;
}

#define VFS_LOG(level, tag, fmt, ...)                                                        \
    do {                                                                                     \
        const vfs_os_hook_t *_vfs_log_hook = g_vfs_os;                                       \
        if (_vfs_log_hook && _vfs_log_hook->log) {                                           \
            _vfs_log_hook->log((level), (tag), (fmt), ##__VA_ARGS__);                        \
        }                                                                                    \
    } while (0)

#define VFS_LOGE(tag, fmt, ...) VFS_LOG(VFS_LOG_ERR,   tag, fmt, ##__VA_ARGS__)
#define VFS_LOGW(tag, fmt, ...) VFS_LOG(VFS_LOG_WARN,  tag, fmt, ##__VA_ARGS__)
#define VFS_LOGI(tag, fmt, ...) VFS_LOG(VFS_LOG_INFO,  tag, fmt, ##__VA_ARGS__)
#define VFS_LOGD(tag, fmt, ...) VFS_LOG(VFS_LOG_DEBUG, tag, fmt, ##__VA_ARGS__)
#define VFS_LOGV(tag, fmt, ...) VFS_LOGD(tag, fmt, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif
