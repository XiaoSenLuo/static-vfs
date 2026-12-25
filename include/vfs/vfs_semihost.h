/*
 * SPDX-FileCopyrightText: 2020-2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "vfs/vfs_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Register a semihosting VFS at the given base path.
 *
 * Requires a debugger connected (OpenOCD) implementing the Espressif
 * semihosting extensions; the os-hook debugger_attached() is consulted.
 *
 * @param base_path path prefix, e.g. "/host"
 */
vfs_err_t vfs_semihost_register(const char *base_path);

/**
 * @brief Unregister the semihosting VFS registered at base_path.
 */
vfs_err_t vfs_semihost_unregister(const char *base_path);

#ifdef __cplusplus
}
#endif
