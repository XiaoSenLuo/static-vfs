/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "vfs/vfs_os_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Get the ThreadX os-hook table.
 * Link with vfs_os_threadx and pass the result to vfs_os_install_hooks().
 * Assumes a 1 ms system tick; adapt tx_sem_take() otherwise.
 */
const vfs_os_hook_t *vfs_os_hooks_threadx(void);

#ifdef __cplusplus
}
#endif
