/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Error codes, ported from the esp_err_t subset used by IDF's VFS.
 */
typedef int vfs_err_t;

#define VFS_OK                      0
#define VFS_FAIL                    1
#define VFS_ERR_NO_MEM              0x101
#define VFS_ERR_INVALID_ARG         0x102
#define VFS_ERR_INVALID_STATE       0x103
#define VFS_ERR_NOT_SUPPORTED       0x104
#define VFS_ERR_NOT_FOUND           0x105
#define VFS_ERR_INVALID_VERSION     0x106

/**
 * @brief Return a short string describing an error code.
 */
const char *vfs_err_to_name(vfs_err_t code);

#ifdef __cplusplus
}
#endif
