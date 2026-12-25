/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vfs/vfs_err.h"

const char *vfs_err_to_name(vfs_err_t code)
{
    switch (code) {
    case VFS_OK:
        return "VFS_OK";
    case VFS_FAIL:
        return "VFS_FAIL";
    case VFS_ERR_NO_MEM:
        return "VFS_ERR_NO_MEM";
    case VFS_ERR_INVALID_ARG:
        return "VFS_ERR_INVALID_ARG";
    case VFS_ERR_INVALID_STATE:
        return "VFS_ERR_INVALID_STATE";
    case VFS_ERR_NOT_SUPPORTED:
        return "VFS_ERR_NOT_SUPPORTED";
    case VFS_ERR_NOT_FOUND:
        return "VFS_ERR_NOT_FOUND";
    case VFS_ERR_INVALID_VERSION:
        return "VFS_ERR_INVALID_VERSION";
    default:
        return "UNKNOWN_ERR";
    }
}
