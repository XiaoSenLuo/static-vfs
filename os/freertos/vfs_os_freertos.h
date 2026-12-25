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
 * @brief Get the FreeRTOS os-hook table.
 * Link with vfs_os_freertos and pass the result to vfs_os_install_hooks().
 * See os/freertos/vfs_os_freertos.c for port adaptation notes.
 */
const vfs_os_hook_t *vfs_os_hooks_freertos(void);

#ifdef __cplusplus
}
#endif
