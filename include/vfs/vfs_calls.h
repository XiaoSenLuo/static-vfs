/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/vfs_calls.c (libc retarget section).
 *
 * With VFS_SYSCALL_RETARGET enabled, src/vfs_calls.c defines the libc syscall
 * names (open/read/write/close/..., opendir/readdir/..., tcgetattr/... and
 * the newlib _open_r/_write_r/... family) as forwarders onto the vfs_* syscall
 * face, so an RTOS project's libc calls land in the VFS. This header only
 * exposes the linker hook; the syscall prototypes themselves come from the
 * toolchain's own libc headers.
 *
 * Usage:
 * - VFS_SYSCALL_RETARGET=ON           build the retarget layer (default off;
 *                                     on host builds the libc symbol names
 *                                     would clash with the host libc)
 * - VFS_SYSCALL_ALIAS=ON              use __attribute__((alias("vfs_xxx")))
 *                                     for the names whose signature matches
 *                                     the vfs_* face exactly, instead of
 *                                     forwarder functions (GCC/Clang only;
 *                                     see src/vfs_calls_alias.inc)
 * - link with -u vfs_include_syscalls_impl (added by the CMake package) so
 *   the retarget object is kept even when no symbol references it yet
 *
 * Heap and process syscalls (_sbrk, _exit, _getpid, _kill, environ, ...)
 * remain the application's responsibility. When the option is on, newlib
 * stdio (printf/fopen) routes through _write_r/_open_r into the VFS, so
 * fds 0/1/2 must be registered before stdio is used.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Linker hook referenced by `-u vfs_include_syscalls_impl`.
 *
 * Empty on purpose: it exists so the linker keeps src/vfs_calls.c in the
 * link even if nothing references a syscall name directly (e.g. when
 * --gc-sections prunes unreferenced archive members).
 */
void vfs_include_syscalls_impl(void);

#ifdef __cplusplus
}
#endif
