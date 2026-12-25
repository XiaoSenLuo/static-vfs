/*
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/private_include/esp_vfs_private.h.
 * The heap-allocated vfs_entry_t with flexible path array becomes a
 * fixed-size struct in a static table.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "vfs/vfs_config.h"
#include "vfs/vfs_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LEN_PATH_PREFIX_IGNORED SIZE_MAX /* special length value for VFS which is never recognised by open() */

typedef struct vfs_entry_ {
    int flags;                     /*!< VFS_FLAG_CONTEXT_PTR and/or VFS_FLAG_READONLY_FS or VFS_FLAG_DEFAULT */
    const vfs_fs_ops_t *vfs;       /*!< contains pointers to VFS functions */
    void *ctx;                     /*!< optional pointer which can be passed to VFS */
    int offset;                    /*!< index of this structure in s_vfs array */
    size_t path_prefix_len;        /*!< length of the string in path_prefix, not the size of the array */
    char path_prefix[VFS_PATH_MAX + 1]; /*!< path prefix mapped to this VFS */
} vfs_entry_t;

/**
 * Get vfs for a given absolute path (longest-prefix match).
 *
 * @return Pointer to the vfs_entry_t, or NULL if no VFS matches.
 */
const vfs_entry_t *get_vfs_for_path(const char *path);

/**
 * Get vfs for a given VFS index.
 *
 * @return Pointer to the vfs_entry_t, or NULL if index is invalid/unregistered.
 */
const vfs_entry_t *get_vfs_for_index(int index);

#ifdef __cplusplus
}
#endif
