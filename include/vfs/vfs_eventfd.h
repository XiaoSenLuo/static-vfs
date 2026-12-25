/*
 * SPDX-FileCopyrightText: 2021-2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stddef.h>
#include <sys/types.h>

#include "vfs/vfs_err.h"

#define EFD_SUPPORT_ISR (1 << 4)

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Eventfd vfs initialization settings
 */
typedef struct {
    size_t max_fds;     /*!< The maximum number of eventfds supported.
                             Clamped to VFS_EVENTFD_MAX_FDS at registration. */
} vfs_eventfd_config_t;

#define VFS_EVENTD_CONFIG_DEFAULT() (vfs_eventfd_config_t) { \
      .max_fds = VFS_EVENTFD_MAX_FDS, \
};

/**
 * @brief Registers the event vfs. Must be called after vfs_init().
 */
vfs_err_t vfs_eventfd_register(const vfs_eventfd_config_t *config);

/**
 * @brief Unregisters the event vfs.
 */
vfs_err_t vfs_eventfd_unregister(void);

/**
 * @brief Creates an event file descriptor.
 *
 * The behavior of read, write and select is the same as man(2) eventfd with
 * EFD_SEMAPHORE **NOT** specified. A flag EFD_SUPPORT_ISR has been added;
 * it is required to write to event fds in interrupt handlers. Accessing the
 * control blocks of event fds with EFD_SUPPORT_ISR disables interrupts
 * temporarily (via the os-hook irq_lock/irq_unlock).
 *
 * @return The global file descriptor if successful, -1 if an error happens.
 */
int vfs_eventfd(unsigned int initval, int flags);

#ifdef __cplusplus
}
#endif
