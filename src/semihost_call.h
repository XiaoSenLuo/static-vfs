/*
 * SPDX-FileCopyrightText: 2022 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Semihosting call numbers and wrappers for OpenOCD, ported from ESP-IDF
 * components/vfs/openocd_semihosting.h. In OpenOCD, ARM semihosting call
 * numbers and parameters are used for RISC-V, Xtensa and ARM targets.
 *
 * Only the low-level break instruction differs per architecture; the call
 * numbers and the wrapper functions below are portable.
 */
#pragma once

#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEMIHOSTING_SYS_OPEN            0x01
#define SEMIHOSTING_SYS_CLOSE           0x02
#define SEMIHOSTING_SYS_WRITEC          0x03
#define SEMIHOSTING_SYS_WRITE0          0x04
#define SEMIHOSTING_SYS_WRITE           0x05
#define SEMIHOSTING_SYS_READ            0x06
#define SEMIHOSTING_SYS_READC           0x07
#define SEMIHOSTING_SYS_ISERROR         0x08
#define SEMIHOSTING_SYS_ISTTY           0x09
#define SEMIHOSTING_SYS_SEEK            0x0A
#define SEMIHOSTING_SYS_FLEN            0x0C
#define SEMIHOSTING_SYS_REMOVE          0x0E
#define SEMIHOSTING_SYS_RENAME          0x0F
#define SEMIHOSTING_SYS_CLOCK           0x10
#define SEMIHOSTING_SYS_TIME            0x11
#define SEMIHOSTING_SYS_SYSTEM          0x12
#define SEMIHOSTING_SYS_ERRNO           0x13
#define SEMIHOSTING_SYS_GET_CMDLINE     0x15
#define SEMIHOSTING_SYS_HEAPINFO        0x16
#define SEMIHOSTING_SYS_EXIT            0x18
#define SEMIHOSTING_SYS_EXIT_EXTENDED   0x20

/* This call is an Espressif OpenOCD extension to send the version
 * information to the host. This lets the host support different IDF versions,
 * allowing semihosting interface to be modified over time.
 *
 * The parameters of this call are:
 * - pointer to the version info structure,
 * - size of the version info structure.
 *
 * At present, the structure should contain a single word, indicating
 * the semihosting interface version used by the target.
 *
 * If the syscall is recognized, the return value is zero.
 */
#define ESP_SEMIHOSTING_SYS_DRV_INFO                0x100

/* 0x101...0x104 used by RiscV for custom semihosting calls */

/* Other Espressif extension sys calls */
#define ESP_SEMIHOSTING_SYS_SEEK                    0x105   /* custom lseek with whence */
/* not implemented yet */
#define ESP_SEMIHOSTING_SYS_MKDIR                   0x106
#define ESP_SEMIHOSTING_SYS_OPENDIR                 0x107
#define ESP_SEMIHOSTING_SYS_READDIR                 0x108
#define ESP_SEMIHOSTING_SYS_READDIR_R               0x109
#define ESP_SEMIHOSTING_SYS_SEEKDIR                 0x10A
#define ESP_SEMIHOSTING_SYS_TELLDIR                 0x10B
#define ESP_SEMIHOSTING_SYS_CLOSEDIR                0x10C
#define ESP_SEMIHOSTING_SYS_RMDIR                   0x10D
#define ESP_SEMIHOSTING_SYS_ACCESS                  0x10E
#define ESP_SEMIHOSTING_SYS_TRUNCATE                0x10F
#define ESP_SEMIHOSTING_SYS_UTIME                   0x110
#define ESP_SEMIHOSTING_SYS_FSTAT                   0x111
#define ESP_SEMIHOSTING_SYS_STAT                    0x112
#define ESP_SEMIHOSTING_SYS_FSYNC                   0x113
#define ESP_SEMIHOSTING_SYS_LINK                    0x114
#define ESP_SEMIHOSTING_SYS_UNLINK                  0x115

/*  Semihosting version bumped to 2. Changelog;
    1 - Memory based approach with 2 registers implemented as defined in the ARM standard.
    2 - User defined syscall numbers located between 0x100-0x1FF
    3 - The break instruction operands updated to (1, 14)
    4 - Absolute path support is dropped
*/
#define SEMIHOSTING_DRV_VERSION 2

/**
 * @brief Perform a semihosting call, without retrieving errno.
 *
 * The id goes in the first register, the pointer to the argument block in the
 * second; the breakpoint transfers control to the debugger. The conventions
 * match those used by OpenOCD for all supported targets:
 * - ARM 32-bit: r0/r1, bkpt 0xAB
 * - ARM 64-bit: x0/x1, hlt 0xF000
 * - RISC-V: a0/a1, the slli/ebreak/srai sequence OpenOCD detects
 * - Xtensa: a2/a3, break 1, 14
 * - Other (e.g. host builds): unsupported, returns -1.
 */
static inline long semihosting_call_noerrno(long id, long *data)
{
#if defined(__arm__) && !defined(__thumb2__)
    register long r0 __asm__("r0") = id;
    register long r1 __asm__("r1") = (long)(intptr_t) data;
    __asm__ volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
#elif defined(__arm__) && defined(__thumb2__)
    register long r0 __asm__("r0") = id;
    register long r1 __asm__("r1") = (long)(intptr_t) data;
    __asm__ volatile(".byte 0xBE, 0xAB" /* bkpt 0xAB in Thumb */ : "+r"(r0) : "r"(r1) : "memory");
    return r0;
#elif defined(__aarch64__)
    register long x0 __asm__("x0") = id;
    register long x1 __asm__("x1") = (long)(intptr_t) data;
    __asm__ volatile("hlt 0xF000" : "+r"(x0) : "r"(x1) : "memory");
    return x0;
#elif defined(__riscv) && (__riscv_xlen == 32)
    register long a0 __asm__("a0") = id;
    register long a1 __asm__("a1") = (long)(intptr_t) data;
    __asm__ volatile(
        ".option push\n"
        ".option norvc\n"
        "slli x0, x0, 0x1f\n"
        "ebreak\n"
        "srai x0, x0, 7\n"
        ".option pop"
        : "+r"(a0) : "r"(a1) : "memory");
    return a0;
#elif defined(__xtensa__)
    register long a2 __asm__("a2") = id;
    register long a3 __asm__("a3") = (long)(intptr_t) data;
    __asm__ volatile("break 1, 14" : "+a"(a2) : "a"(a3) : "memory");
    return a2;
#else
    (void) id;
    (void) data;
    return -1;
#endif
}

/**
 * @brief Perform semihosting call and retrieve errno
 *
 * @param id    semihosting call number
 * @param data  data block to pass to the host; number of items and their
 *              meaning depends on the semihosting call. See the spec for
 *              details.
 * @param[out] out_errno  output, errno value from the host. Only set if
 *                        the return value is negative.
 * @return   return value from the host
 */
static inline long semihosting_call(long id, long *data, int *out_errno)
{
    long ret = semihosting_call_noerrno(id, data);
    if (ret < 0) {
        const int semihosting_sys_errno = SEMIHOSTING_SYS_ERRNO;
        *out_errno = (int)semihosting_call_noerrno(semihosting_sys_errno, NULL);
    }
    return ret;
}

static inline int semihosting_open(const char *path, int open_mode, int mode)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t) path, open_mode, (long) strlen(path), 0};
    (void) mode;  // unused in OpenOCD
    int result = (int)semihosting_call(SEMIHOSTING_SYS_OPEN, args, &host_errno);
    if (result < 0) {
        errno = host_errno;
    }
    return result;
}

static inline ssize_t semihosting_write(int fd, const void *data, size_t size)
{
    int host_errno = 0;
    long args[] = {fd, (long)(intptr_t) data, (long) size, 0};
    ssize_t ret = (ssize_t)semihosting_call(SEMIHOSTING_SYS_WRITE, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
        return ret;
    }
    /* On success, write syscall returns the number of bytes NOT written,
     * adjust the return value to match POSIX.
     */
    return size - (ssize_t)ret;
}

static inline ssize_t semihosting_read(int fd, void *data, size_t size)
{
    int host_errno = 0;
    long args[] = {fd, (long)(intptr_t) data, (long) size, 0};
    ssize_t ret = (ssize_t)semihosting_call(SEMIHOSTING_SYS_READ, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
        return ret;
    }
    /* On success, read syscall returns the number of bytes NOT read,
     * adjust the return value to match POSIX.
     */
    return size - (ssize_t)ret;
}

static inline int semihosting_close(int fd)
{
    int host_errno = 0;
    long args[] = {fd, 0, 0, 0};
    int ret = (int)semihosting_call(SEMIHOSTING_SYS_CLOSE, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline off_t semihosting_seek(int fd, off_t offset, int mode)
{
    int host_errno = 0;
    long args[] = {fd, offset, mode, 0};
    off_t ret = (off_t)semihosting_call(ESP_SEMIHOSTING_SYS_SEEK, args, &host_errno);
    if (ret == -1) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_ver_info(void)
{
    int host_errno = 0;
    struct {
        int version;
    } ver_info = { SEMIHOSTING_DRV_VERSION };
    long args[] = {(long)(intptr_t) &ver_info, sizeof(ver_info), 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_DRV_INFO, args, &host_errno);
    (void) host_errno;  /* errno not set by this call */
    return ret;
}

static inline int semihosting_fstat(int fd, struct stat *statbuf)
{
    int host_errno = 0;
    long args[] = {fd, (long)(intptr_t)statbuf, 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_FSTAT, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_fsync(int fd)
{
    int host_errno = 0;
    long args[] = {fd, 0, 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_FSYNC, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

#ifdef VFS_SUPPORT_DIR
static inline int semihosting_mkdir(const char *host_path, mode_t mode)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, mode, (long) strlen(host_path), 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_MKDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_rmdir(const char *host_path)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, (long) strlen(host_path), 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_RMDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_access(const char *host_path, int mode)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, mode, (long) strlen(host_path), 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_ACCESS, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_truncate(const char *host_path, off_t length)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, length, (long) strlen(host_path), 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_TRUNCATE, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_utime(const char *host_path, const struct utimbuf *times)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, (long)(intptr_t)times, (long) strlen(host_path), 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_UTIME, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_stat(const char *host_path, struct stat *statbuf)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, (long)(intptr_t)statbuf, (long) strlen(host_path), 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_STAT, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_rename(const char *old_name, const char *new_name)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)old_name, (long)strlen(old_name), (long)(intptr_t)new_name, (long)strlen(new_name)};
    int ret = (int)semihosting_call(SEMIHOSTING_SYS_RENAME, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_link(const char *path1, const char *path2)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)path1, (long)strlen(path1), (long)(intptr_t)path2, (long)strlen(path2)};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_LINK, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_unlink(const char *host_path)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, (long) strlen(host_path), 0, 0};
    int ret = (int)semihosting_call(SEMIHOSTING_SYS_REMOVE, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_opendir(const char *host_path, long *dir_handle)
{
    int host_errno = 0;
    long args[] = {(long)(intptr_t)host_path, (long)(intptr_t)dir_handle, (long) strlen(host_path), 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_OPENDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_closedir(int dir_handle)
{
    int host_errno = 0;
    long args[] = {dir_handle, 0, 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_CLOSEDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_readdir(long dirent_struct_ptr, int dir_handle)
{
    int host_errno = 0;
    long args[] = {dir_handle, dirent_struct_ptr, 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_READDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_telldir(int dir_handle)
{
    int host_errno = 0;
    long args[] = {dir_handle, 0, 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_TELLDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}

static inline int semihosting_seekdir(int dir_handle, long offset)
{
    int host_errno = 0;
    long args[] = {dir_handle, offset, 0, 0};
    int ret = (int)semihosting_call(ESP_SEMIHOSTING_SYS_SEEKDIR, args, &host_errno);
    if (ret < 0) {
        errno = host_errno;
    }
    return ret;
}
#endif // VFS_SUPPORT_DIR

#ifdef __cplusplus
}
#endif
