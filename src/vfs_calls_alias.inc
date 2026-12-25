/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/vfs_calls.c (alias/retarget section).
 *
 * Included at the end of src/vfs.c: GCC/Clang require the target of an alias
 * attribute to be defined in the same translation unit, so these
 * declarations must live here, next to the vfs_* definitions, rather than in
 * src/vfs_calls.c. Only names whose signature matches the vfs_* face exactly
 * are aliased; open/fcntl/ioctl and the newlib _xxx_r family are forwarders
 * in src/vfs_calls.c in both modes.
 *
 * Self-gating: expands to nothing unless VFS_SYSCALL_RETARGET and
 * VFS_SYSCALL_ALIAS are both enabled and the compiler is GCC/Clang.
 */

#if defined(VFS_SYSCALL_RETARGET) && defined(VFS_SYSCALL_ALIAS) && defined(__GNUC__)

#if defined(VFS_SUPPORT_DIR) && !defined(VFS_HAVE_DIRENT_H)
/* Bare-metal newlib provides no DIR; the vfs handle becomes the libc type. */
typedef vfs_dir_t DIR;
#endif

#pragma GCC diagnostic push
/* With a libc <dirent.h>, DIR* and vfs_dir_t* are pointer-compatible but
 * distinct types; every DIR* in the program originates from our opendir()
 * because we override the whole entry-point family. */
#pragma GCC diagnostic ignored "-Wattribute-alias"

#ifdef VFS_SUPPORT_IO
int close(int fd) __attribute__((alias("vfs_close")));
#if !defined(_WIN32)
/* see src/vfs_calls.c: mingw-w64 declares incompatible msvcrt variants */
ssize_t read(int fd, void *dst, size_t size) __attribute__((alias("vfs_read")));
ssize_t write(int fd, const void *data, size_t size) __attribute__((alias("vfs_write")));
#endif // !_WIN32
ssize_t pread(int fd, void *dst, size_t size, off_t offset) __attribute__((alias("vfs_pread")));
ssize_t pwrite(int fd, const void *src, size_t size, off_t offset) __attribute__((alias("vfs_pwrite")));
off_t lseek(int fd, off_t offset, int whence) __attribute__((alias("vfs_lseek")));
int fstat(int fd, struct stat *st) __attribute__((alias("vfs_fstat")));
int fsync(int fd) __attribute__((alias("vfs_fsync")));
#endif // VFS_SUPPORT_IO

#if defined(VFS_SUPPORT_SELECT) && !defined(_WIN32)
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout)
    __attribute__((alias("vfs_select")));
#endif // VFS_SUPPORT_SELECT && !_WIN32

#ifdef VFS_SUPPORT_DIR
#if !defined(_WIN32)
int stat(const char *path, struct stat *st) __attribute__((alias("vfs_stat")));
#endif // !_WIN32
int link(const char *n1, const char *n2) __attribute__((alias("vfs_link")));
int unlink(const char *path) __attribute__((alias("vfs_unlink")));
int rename(const char *src, const char *dst) __attribute__((alias("vfs_rename")));
int truncate(const char *path, off_t length) __attribute__((alias("vfs_truncate")));
int ftruncate(int fd, off_t length) __attribute__((alias("vfs_ftruncate")));
int access(const char *path, int amode) __attribute__((alias("vfs_access")));
#if !defined(_WIN32)
int utime(const char *path, const struct utimbuf *times) __attribute__((alias("vfs_utime")));
int mkdir(const char *name, mode_t mode) __attribute__((alias("vfs_mkdir")));
#endif // !_WIN32
int rmdir(const char *name) __attribute__((alias("vfs_rmdir")));
DIR *opendir(const char *name) __attribute__((alias("vfs_opendir")));
struct dirent *readdir(DIR *pdir) __attribute__((alias("vfs_readdir")));
int readdir_r(DIR *pdir, struct dirent *entry, struct dirent **out_dirent)
    __attribute__((alias("vfs_readdir_r")));
long telldir(DIR *pdir) __attribute__((alias("vfs_telldir")));
void seekdir(DIR *pdir, long loc) __attribute__((alias("vfs_seekdir")));
void rewinddir(DIR *pdir) __attribute__((alias("vfs_rewinddir")));
int closedir(DIR *pdir) __attribute__((alias("vfs_closedir")));
#endif // VFS_SUPPORT_DIR

#ifdef VFS_SUPPORT_TERMIOS
int tcgetattr(int fd, struct termios *p) __attribute__((alias("vfs_tcgetattr")));
int tcsetattr(int fd, int optional_actions, const struct termios *p) __attribute__((alias("vfs_tcsetattr")));
int tcdrain(int fd) __attribute__((alias("vfs_tcdrain")));
int tcflush(int fd, int select) __attribute__((alias("vfs_tcflush")));
int tcflow(int fd, int action) __attribute__((alias("vfs_tcflow")));
pid_t tcgetsid(int fd) __attribute__((alias("vfs_tcgetsid")));
int tcsendbreak(int fd, int duration) __attribute__((alias("vfs_tcsendbreak")));
#endif // VFS_SUPPORT_TERMIOS

#pragma GCC diagnostic pop

#endif // VFS_SYSCALL_RETARGET && VFS_SYSCALL_ALIAS && __GNUC__
