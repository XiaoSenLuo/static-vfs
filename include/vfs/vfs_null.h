/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "vfs/vfs_err.h"
#include "vfs/vfs_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Register a /dev/null VFS.
 *
 * Reads return EOF, writes consume everything. Must be called after vfs_init().
 */
vfs_err_t vfs_null_register(void);

/**
 * @brief Get the ops structure of the null filesystem (for vfs_register_fs
 * under a custom path).
 */
const vfs_fs_ops_t *vfs_null_get_vfs(void);

#ifdef __cplusplus
}
#endif
