/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/vfs_calls.c (libc retarget section):
 * - the esp_vfs_* dispatch halves are not ported: src/vfs.c already provides
 *   the whole syscall face (vfs_open/vfs_read/...) using plain errno, with
 *   no newlib reent
 * - ESP-IDF could use __attribute__((alias)) for every retargeted name
 *   because its esp_vfs_* functions themselves carried the libc signatures.
 *   Here only names whose signature matches the vfs_* face exactly can be
 *   aliased (VFS_SYSCALL_ALIAS, declarations in src/vfs_calls_alias.inc,
 *   included from src/vfs.c so the alias targets stay in the same
 *   translation unit as required by GCC/Clang); open/fcntl/ioctl (variadic
 *   vs fixed arguments) and the newlib _xxx_r family (extra struct _reent
 *   argument) are thin forwarders in both modes
 * - the newlib _xxx_r variants ignore their struct _reent argument: on
 *   newlib the errno macro resolves to __getreent()->_errno and the core
 *   sets plain errno, so the value lands in the caller's per-thread slot
 * - directory streams are vfs_dir_t handles; they are cast to libc DIR*
 *   (or become the DIR type itself when the toolchain has no <dirent.h>)
 */

/* Expose POSIX declarations under -std=c99 (__STRICT_ANSI__) on glibc/MinGW. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "vfs/vfs.h"
#include "vfs_internal.h"

#include <fcntl.h>
#include <stdarg.h>

/**
 * @brief Linker hook keeping the retarget object alive.
 *
 * Referenced by the `-u vfs_include_syscalls_impl` link option (added by the
 * build when VFS_SYSCALL_RETARGET is on) so this object is pulled into the
 * link even before anything references a syscall name directly.
 */
void vfs_include_syscalls_impl(void)
{
}

#if defined(VFS_SYSCALL_RETARGET)

#if defined(VFS_SUPPORT_DIR) && !defined(VFS_HAVE_DIRENT_H)
/* Bare-metal newlib provides no DIR; the vfs handle becomes the libc type. */
typedef vfs_dir_t DIR;
#endif

#if !defined(VFS_SYSCALL_ALIAS)

/*
 * Strong forwarder definitions (default): portable to any compiler/ABI.
 */

#ifdef VFS_SUPPORT_IO
int close(int fd)
{
    return vfs_close(fd);
}

#if !defined(_WIN32)
/* read/write stay with the host libc on Windows: mingw-w64's <io.h>
 * declares the msvcrt variants (int-returning), which conflict with the
 * POSIX signatures the vfs_* face uses. */
ssize_t read(int fd, void *dst, size_t size)
{
    return vfs_read(fd, dst, size);
}

ssize_t write(int fd, const void *data, size_t size)
{
    return vfs_write(fd, data, size);
}
#endif // !_WIN32

ssize_t pread(int fd, void *dst, size_t size, off_t offset)
{
    return vfs_pread(fd, dst, size, offset);
}

ssize_t pwrite(int fd, const void *src, size_t size, off_t offset)
{
    return vfs_pwrite(fd, src, size, offset);
}

off_t lseek(int fd, off_t offset, int whence)
{
    return vfs_lseek(fd, offset, whence);
}

int fstat(int fd, struct stat *st)
{
    return vfs_fstat(fd, st);
}

int fsync(int fd)
{
    return vfs_fsync(fd);
}
#endif // VFS_SUPPORT_IO

#if defined(VFS_SUPPORT_SELECT) && !defined(_WIN32)
/* Skip plain select() on Windows hosts: it would clash with the ws2_32
 * import of the same name. */
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout)
{
    return vfs_select(nfds, readfds, writefds, errorfds, timeout);
}
#endif // VFS_SUPPORT_SELECT && !_WIN32

#ifdef VFS_SUPPORT_DIR
#if !defined(_WIN32)
/* stat is an inline function in mingw-w64's <sys/stat.h>; skip it there. */
int stat(const char *path, struct stat *st)
{
    return vfs_stat(path, st);
}
#endif // !_WIN32

int link(const char *n1, const char *n2)
{
    return vfs_link(n1, n2);
}

int unlink(const char *path)
{
    return vfs_unlink(path);
}

int rename(const char *src, const char *dst)
{
    return vfs_rename(src, dst);
}

int truncate(const char *path, off_t length)
{
    return vfs_truncate(path, length);
}

int ftruncate(int fd, off_t length)
{
    return vfs_ftruncate(fd, length);
}

int access(const char *path, int amode)
{
    return vfs_access(path, amode);
}

#if !defined(_WIN32)
/* mingw-w64's <sys/utime.h> uses its own struct utimbuf and <io.h> declares
 * a one-argument mkdir; both conflict with the POSIX signatures. */
int utime(const char *path, const struct utimbuf *times)
{
    return vfs_utime(path, times);
}

int mkdir(const char *name, mode_t mode)
{
    return vfs_mkdir(name, mode);
}
#endif // !_WIN32

int rmdir(const char *name)
{
    return vfs_rmdir(name);
}

DIR *opendir(const char *name)
{
    return (DIR *)vfs_opendir(name);
}

struct dirent *readdir(DIR *pdir)
{
    return vfs_readdir((vfs_dir_t *)pdir);
}

int readdir_r(DIR *pdir, struct dirent *entry, struct dirent **out_dirent)
{
    return vfs_readdir_r((vfs_dir_t *)pdir, entry, out_dirent);
}

long telldir(DIR *pdir)
{
    return vfs_telldir((vfs_dir_t *)pdir);
}

void seekdir(DIR *pdir, long loc)
{
    vfs_seekdir((vfs_dir_t *)pdir, loc);
}

void rewinddir(DIR *pdir)
{
    vfs_rewinddir((vfs_dir_t *)pdir);
}

int closedir(DIR *pdir)
{
    return vfs_closedir((vfs_dir_t *)pdir);
}
#endif // VFS_SUPPORT_DIR

#ifdef VFS_SUPPORT_TERMIOS
int tcgetattr(int fd, struct termios *p)
{
    return vfs_tcgetattr(fd, p);
}

int tcsetattr(int fd, int optional_actions, const struct termios *p)
{
    return vfs_tcsetattr(fd, optional_actions, p);
}

int tcdrain(int fd)
{
    return vfs_tcdrain(fd);
}

int tcflush(int fd, int select)
{
    return vfs_tcflush(fd, select);
}

int tcflow(int fd, int action)
{
    return vfs_tcflow(fd, action);
}

pid_t tcgetsid(int fd)
{
    return vfs_tcgetsid(fd);
}

int tcsendbreak(int fd, int duration)
{
    return vfs_tcsendbreak(fd, duration);
}
#endif // VFS_SUPPORT_TERMIOS

#endif // !VFS_SYSCALL_ALIAS

/*
 * Forwarders used in both modes: their signatures differ from the vfs_* face
 * (variadic open/fcntl, va_list-carrying ioctl), so no alias is possible.
 */

#ifdef VFS_SUPPORT_IO
int open(const char *path, int flags, ...)
{
    /* Mirrors newlib's open(): mode is extracted unconditionally; drivers
     * ignore it unless O_CREAT is set. */
    va_list args;
    va_start(args, flags);
    int mode = va_arg(args, int);
    va_end(args);
    return vfs_open(path, flags, mode);
}

int fcntl(int fd, int cmd, ...)
{
    va_list args;
    va_start(args, cmd);
    int arg = va_arg(args, int);
    va_end(args);
    return vfs_fcntl(fd, cmd, arg);
}

int ioctl(int fd, int cmd, ...)
{
    va_list args;
    va_start(args, cmd);
    int ret = vfs_ioctl_valist(fd, cmd, args);
    va_end(args);
    return ret;
}
#endif // VFS_SUPPORT_IO

/*
 * newlib adapter layer: newlib's own libc entry points (open(), stdio via
 * _write_r, ...) call these; errno set through the plain errno macro by the
 * core ends up in __getreent()->_errno, so the reent argument is ignored.
 */
#if defined(VFS_HAVE_SYS_REENT_H)
#include <sys/reent.h>
#if defined(__NEWLIB__) || defined(_NEWLIB_VERSION)

int _open_r(struct _reent *r, const char *path, int flags, int mode)
{
    (void) r;
    return vfs_open(path, flags, mode);
}

int _close_r(struct _reent *r, int fd)
{
    (void) r;
    return vfs_close(fd);
}

ssize_t _read_r(struct _reent *r, int fd, void *dst, size_t size)
{
    (void) r;
    return vfs_read(fd, dst, size);
}

ssize_t _write_r(struct _reent *r, int fd, const void *data, size_t size)
{
    (void) r;
    return vfs_write(fd, data, size);
}

off_t _lseek_r(struct _reent *r, int fd, off_t offset, int whence)
{
    (void) r;
    return vfs_lseek(fd, offset, whence);
}

int _fcntl_r(struct _reent *r, int fd, int cmd, int arg)
{
    (void) r;
    return vfs_fcntl(fd, cmd, arg);
}

int _fstat_r(struct _reent *r, int fd, struct stat *st)
{
    (void) r;
    return vfs_fstat(fd, st);
}

#ifdef VFS_SUPPORT_DIR
int _stat_r(struct _reent *r, const char *path, struct stat *st)
{
    (void) r;
    return vfs_stat(path, st);
}

int _link_r(struct _reent *r, const char *n1, const char *n2)
{
    (void) r;
    return vfs_link(n1, n2);
}

int _unlink_r(struct _reent *r, const char *path)
{
    (void) r;
    return vfs_unlink(path);
}

int _rename_r(struct _reent *r, const char *src, const char *dst)
{
    (void) r;
    return vfs_rename(src, dst);
}
#endif // VFS_SUPPORT_DIR

#endif // __NEWLIB__
#endif // VFS_HAVE_SYS_REENT_H

#endif // VFS_SYSCALL_RETARGET
