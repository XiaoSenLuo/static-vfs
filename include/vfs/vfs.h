/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/include/esp_vfs.h:
 * - esp_ / ESP_ prefixes renamed to vfs_ / VFS_
 * - newlib reent/errno plumbing removed; plain errno is used
 * - directory streams are vfs_dir_t handles from a static pool instead of
 *   newlib DIR* (dd_vfs_idx was an Espressif libc extension)
 * - newlib syscall aliases live in src/vfs_calls.c behind the
 *   VFS_SYSCALL_RETARGET build option (vfs/vfs_calls.h)
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include <utime.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "vfs/vfs_config.h"
#include "vfs/vfs_err.h"
#include "vfs/vfs_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef FD_SETSIZE
#define FD_SETSIZE 8
#endif

/**
 * Maximum number of (global) file descriptors.
 */
#define MAX_FDS FD_SETSIZE /* for compatibility with fd_set and select() */

/**
 * Default value of flags member in vfs_ops_t structure.
 */
#define VFS_FLAG_DEFAULT (1 << 0)

/**
 * Flag which indicates that FS needs extra context pointer in syscalls.
 */
#define VFS_FLAG_CONTEXT_PTR (1 << 1)

/**
 * Flag which indicates that FS is located on read-only partition.
 */
#define VFS_FLAG_READONLY_FS (1 << 2)

/**
 * Flag which indicates that the vfs_fs_ops_t structure (and subcomponents) is
 * statically allocated: the VFS references it instead of deep-copying it.
 */
#define VFS_FLAG_STATIC (1 << 3)

/**
 * @brief Directory stream handle, allocated from a static pool.
 *
 * Replaces newlib DIR* whose dd_vfs_idx member is an Espressif libc
 * extension not available on other toolchains.
 */
typedef struct vfs_dir {
    int vfs_index;   /*!< index of the VFS owning this stream */
    void *drv_dir;   /*!< opaque handle returned by the driver's opendir */
} vfs_dir_t;

/**
 * @brief VFS definition structure (flat form).
 *
 * This structure should be filled with pointers to corresponding
 * FS driver functions. It is converted (minified) and deep-copied into
 * static pools by vfs_register()/vfs_register_with_id()/vfs_register_fd_range().
 *
 * Some FS implementations expect some state (e.g. pointer to some structure)
 * to be passed in as a first argument. For these implementations,
 * populate the members of this structure which have _p suffix, set
 * flags member to VFS_FLAG_CONTEXT_PTR and provide the context pointer.
 * If the implementation doesn't use this extra argument, populate the
 * members without _p suffix and set flags member to VFS_FLAG_DEFAULT.
 *
 * If the FS driver doesn't provide some of the functions, set corresponding
 * members to NULL.
 */
typedef struct
{
    int flags;      /*!< VFS_FLAG_CONTEXT_PTR and/or VFS_FLAG_READONLY_FS or VFS_FLAG_DEFAULT */
    union {
        ssize_t (*write_p)(void* p, int k, const void * data, size_t size);              /*!< Write with context pointer */
        ssize_t (*write)(int fd, const void * data, size_t size);                        /*!< Write without context pointer */
    };
    union {
        off_t (*lseek_p)(void* p, int fd, off_t size, int mode);                         /*!< Seek with context pointer */
        off_t (*lseek)(int fd, off_t size, int mode);                                    /*!< Seek without context pointer */
    };
    union {
        ssize_t (*read_p)(void* ctx, int fd, void * dst, size_t size);                   /*!< Read with context pointer */
        ssize_t (*read)(int fd, void * dst, size_t size);                                /*!< Read without context pointer */
    };
    union {
        ssize_t (*pread_p)(void *ctx, int fd, void * dst, size_t size, off_t offset);    /*!< pread with context pointer */
        ssize_t (*pread)(int fd, void * dst, size_t size, off_t offset);                 /*!< pread without context pointer */
    };
    union {
        ssize_t (*pwrite_p)(void *ctx, int fd, const void *src, size_t size, off_t offset); /*!< pwrite with context pointer */
        ssize_t (*pwrite)(int fd, const void *src, size_t size, off_t offset);           /*!< pwrite without context pointer */
    };
    union {
        int (*open_p)(void* ctx, const char * path, int flags, int mode);                /*!< open with context pointer */
        int (*open)(const char * path, int flags, int mode);                             /*!< open without context pointer */
    };
    union {
        int (*close_p)(void* ctx, int fd);                                               /*!< close with context pointer */
        int (*close)(int fd);                                                            /*!< close without context pointer */
    };
    union {
        int (*fstat_p)(void* ctx, int fd, struct stat * st);                             /*!< fstat with context pointer */
        int (*fstat)(int fd, struct stat * st);                                          /*!< fstat without context pointer */
    };
#ifdef VFS_SUPPORT_DIR
    union {
        int (*stat_p)(void* ctx, const char * path, struct stat * st);                   /*!< stat with context pointer */
        int (*stat)(const char * path, struct stat * st);                                /*!< stat without context pointer */
    };
    union {
        int (*link_p)(void* ctx, const char* n1, const char* n2);                        /*!< link with context pointer */
        int (*link)(const char* n1, const char* n2);                                     /*!< link without context pointer */
    };
    union {
        int (*unlink_p)(void* ctx, const char *path);                                    /*!< unlink with context pointer */
        int (*unlink)(const char *path);                                                 /*!< unlink without context pointer */
    };
    union {
        int (*rename_p)(void* ctx, const char *src, const char *dst);                    /*!< rename with context pointer */
        int (*rename)(const char *src, const char *dst);                                 /*!< rename without context pointer */
    };
    union {
        void* (*opendir_p)(void* ctx, const char* name);                                 /*!< opendir with context pointer */
        void* (*opendir)(const char* name);                                              /*!< opendir without context pointer */
    };
    union {
        struct dirent* (*readdir_p)(void* ctx, void* drv_dir);                           /*!< readdir with context pointer */
        struct dirent* (*readdir)(void* drv_dir);                                        /*!< readdir without context pointer */
    };
    union {
        int (*readdir_r_p)(void* ctx, void* drv_dir, struct dirent* entry, struct dirent** out_dirent); /*!< readdir_r with context pointer */
        int (*readdir_r)(void* drv_dir, struct dirent* entry, struct dirent** out_dirent);              /*!< readdir_r without context pointer */
    };
    union {
        long (*telldir_p)(void* ctx, void* drv_dir);                                     /*!< telldir with context pointer */
        long (*telldir)(void* drv_dir);                                                  /*!< telldir without context pointer */
    };
    union {
        void (*seekdir_p)(void* ctx, void* drv_dir, long offset);                        /*!< seekdir with context pointer */
        void (*seekdir)(void* drv_dir, long offset);                                     /*!< seekdir without context pointer */
    };
    union {
        int (*closedir_p)(void* ctx, void* drv_dir);                                     /*!< closedir with context pointer */
        int (*closedir)(void* drv_dir);                                                  /*!< closedir without context pointer */
    };
    union {
        int (*mkdir_p)(void* ctx, const char* name, mode_t mode);                        /*!< mkdir with context pointer */
        int (*mkdir)(const char* name, mode_t mode);                                     /*!< mkdir without context pointer */
    };
    union {
        int (*rmdir_p)(void* ctx, const char* name);                                     /*!< rmdir with context pointer */
        int (*rmdir)(const char* name);                                                  /*!< rmdir without context pointer */
    };
#endif // VFS_SUPPORT_DIR
    union {
        int (*fcntl_p)(void* ctx, int fd, int cmd, int arg);                             /*!< fcntl with context pointer */
        int (*fcntl)(int fd, int cmd, int arg);                                          /*!< fcntl without context pointer */
    };
    union {
        int (*ioctl_p)(void* ctx, int fd, int cmd, va_list args);                        /*!< ioctl with context pointer */
        int (*ioctl)(int fd, int cmd, va_list args);                                     /*!< ioctl without context pointer */
    };
    union {
        int (*fsync_p)(void* ctx, int fd);                                               /*!< fsync with context pointer */
        int (*fsync)(int fd);                                                            /*!< fsync without context pointer */
    };
#ifdef VFS_SUPPORT_DIR
    union {
        int (*access_p)(void* ctx, const char *path, int amode);                         /*!< access with context pointer */
        int (*access)(const char *path, int amode);                                      /*!< access without context pointer */
    };
    union {
        int (*truncate_p)(void* ctx, const char *path, off_t length);                    /*!< truncate with context pointer */
        int (*truncate)(const char *path, off_t length);                                 /*!< truncate without context pointer */
    };
    union {
        int (*ftruncate_p)(void* ctx, int fd, off_t length);                             /*!< ftruncate with context pointer */
        int (*ftruncate)(int fd, off_t length);                                          /*!< ftruncate without context pointer */
    };
    union {
        int (*utime_p)(void* ctx, const char *path, const struct utimbuf *times);        /*!< utime with context pointer */
        int (*utime)(const char *path, const struct utimbuf *times);                     /*!< utime without context pointer */
    };
#endif // VFS_SUPPORT_DIR
#ifdef VFS_SUPPORT_TERMIOS
    union {
        int (*tcsetattr_p)(void *ctx, int fd, int optional_actions, const struct termios *p); /*!< tcsetattr with context pointer */
        int (*tcsetattr)(int fd, int optional_actions, const struct termios *p);         /*!< tcsetattr without context pointer */
    };
    union {
        int (*tcgetattr_p)(void *ctx, int fd, struct termios *p);                        /*!< tcgetattr with context pointer */
        int (*tcgetattr)(int fd, struct termios *p);                                     /*!< tcgetattr without context pointer */
    };
    union {
        int (*tcdrain_p)(void *ctx, int fd);                                             /*!< tcdrain with context pointer */
        int (*tcdrain)(int fd);                                                          /*!< tcdrain without context pointer */
    };
    union {
        int (*tcflush_p)(void *ctx, int fd, int select);                                 /*!< tcflush with context pointer */
        int (*tcflush)(int fd, int select);                                              /*!< tcflush without context pointer */
    };
    union {
        int (*tcflow_p)(void *ctx, int fd, int action);                                  /*!< tcflow with context pointer */
        int (*tcflow)(int fd, int action);                                               /*!< tcflow without context pointer */
    };
    union {
        pid_t (*tcgetsid_p)(void *ctx, int fd);                                          /*!< tcgetsid with context pointer */
        pid_t (*tcgetsid)(int fd);                                                       /*!< tcgetsid without context pointer */
    };
    union {
        int (*tcsendbreak_p)(void *ctx, int fd, int duration);                           /*!< tcsendbreak with context pointer */
        int (*tcsendbreak)(int fd, int duration);                                        /*!< tcsendbreak without context pointer */
    };
#endif // VFS_SUPPORT_TERMIOS
#ifdef VFS_SUPPORT_SELECT
    vfs_err_t (*start_select)(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, vfs_select_sem_t sem, void **end_select_args); /*!< start_select: set up I/O multiplexing for the given VFS */
    int (*socket_select)(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout); /*!< socket select; set only for the socket VFS */
    void (*stop_socket_select)(void *sem);    /*!< interrupt socket_select; set only for the socket driver */
    void (*stop_socket_select_isr)(void *sem, bool *woken); /*!< stop_socket_select from ISR; set only for the socket driver */
    void* (*get_socket_select_semaphore)(void); /*!< returns semaphore allocated in the socket driver; set only for the socket driver */
    vfs_err_t (*end_select)(void *end_select_args); /*!< stop I/O multiplexing set up by start_select */
#endif // VFS_SUPPORT_SELECT
} vfs_ops_t;

/**
 * @brief Initialize the library.
 *
 * Creates the internal mutexes via the installed OS hooks. Call after
 * vfs_os_install_hooks() and before any other static-vfs API.
 *
 * @return VFS_OK, or VFS_ERR_INVALID_STATE if hooks were not installed,
 *         VFS_ERR_NO_MEM if mutex creation failed.
 */
vfs_err_t vfs_init(void);

/**
 * Register a virtual filesystem for given path prefix (flat form).
 * Equivalent to vfs_register_common(base_path, strlen(base_path), vfs, ctx, NULL).
 *
 * The vfs_ops_t structure is converted and copied into static pools; the
 * caller's structure may be freed/overwritten after registration.
 *
 * @return VFS_OK, VFS_ERR_NO_MEM if too many VFSes are registered or a pool
 *         is exhausted, VFS_ERR_INVALID_ARG on bad arguments.
 */
vfs_err_t vfs_register(const char* base_path, const vfs_ops_t* vfs, void* ctx);

/**
 * Register a virtual filesystem with an explicit path prefix length, and
 * optionally return the VFS index.
 */
vfs_err_t vfs_register_common(const char* base_path, size_t len, const vfs_ops_t* vfs, void* ctx, int *vfs_index);

/**
 * Register a VFS without a path prefix (FD-only, e.g. sockets), receiving
 * its VFS ID for later vfs_register_fd calls.
 */
vfs_err_t vfs_register_with_id(const vfs_ops_t* vfs, void* ctx, vfs_id_t *vfs_id);

/**
 * Special case function for registering a VFS that uses a method other than
 * open() to open new file descriptors from the interval [min_fd, max_fd).
 *
 * This is a special-purpose function intended for registering socket stacks
 * (e.g. LWIP) to VFS.
 *
 * @return VFS_OK, VFS_ERR_NO_MEM, VFS_ERR_INVALID_ARG if the fd boundaries
 *         are incorrect or the range overlaps other VFS fds (partial
 *         registration is rolled back).
 */
vfs_err_t vfs_register_fd_range(const vfs_ops_t *vfs, void *ctx, int min_fd, int max_fd);

/**
 * Unregister a virtual filesystem for given path prefix.
 *
 * @return VFS_OK, VFS_ERR_INVALID_STATE if no VFS for given prefix is registered
 */
vfs_err_t vfs_unregister(const char* base_path);

/**
 * Unregister a virtual filesystem with the given ID.
 */
vfs_err_t vfs_unregister_with_id(vfs_id_t vfs_id);

/**
 * Register another (permanent, socket-like) file descriptor for a VFS
 * registered by vfs_register_with_id.
 */
vfs_err_t vfs_register_fd(vfs_id_t vfs_id, int *fd);

/**
 * Register another file descriptor with given local_fd for a VFS registered
 * by vfs_register_with_id.
 *
 * @param local_fd The fd in the local vfs. Passing -1 sets the local fd equal
 *                 to the (*fd) value.
 * @param permanent Whether the fd should be kept after close().
 */
vfs_err_t vfs_register_fd_with_local_fd(vfs_id_t vfs_id, int local_fd, bool permanent, int *fd);

/**
 * Unregister a file descriptor belonging to a VFS registered by
 * vfs_register_with_id.
 */
vfs_err_t vfs_unregister_fd(vfs_id_t vfs_id, int fd);

/*
 * Syscall-face functions, called with a global fd. Hook these into your
 * libc syscall table (newlib _open_r etc.) or call them directly.
 */
/**@{*/
int vfs_open(const char * path, int flags, int mode);
int vfs_close(int fd);
ssize_t vfs_read(int fd, void * dst, size_t size);
ssize_t vfs_write(int fd, const void * data, size_t size);
ssize_t vfs_pread(int fd, void *dst, size_t size, off_t offset);
ssize_t vfs_pwrite(int fd, const void *src, size_t size, off_t offset);
off_t vfs_lseek(int fd, off_t size, int mode);
int vfs_fstat(int fd, struct stat * st);
int vfs_fcntl(int fd, int cmd, int arg);
int vfs_fsync(int fd);
int vfs_ioctl(int fd, int cmd, ...);
/**@}*/

#ifdef VFS_SUPPORT_SELECT
/**
 * @brief Synchronous I/O multiplexing which implements the functionality of
 * POSIX select() across registered VFSes.
 *
 * @return The number of descriptors set, or -1 with errno set.
 */
int vfs_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout);

/**
 * @brief Notification from a VFS driver about a read/write/error condition,
 * as requested by a previous start_select call.
 */
void vfs_select_triggered(vfs_select_sem_t sem);

/**
 * @brief ISR version of vfs_select_triggered.
 */
void vfs_select_triggered_isr(vfs_select_sem_t sem, bool *woken);
#endif // VFS_SUPPORT_SELECT

#ifdef VFS_SUPPORT_DIR
int vfs_stat(const char * path, struct stat * st);
int vfs_link(const char* n1, const char* n2);
int vfs_unlink(const char *path);
int vfs_rename(const char *src, const char *dst);
int vfs_utime(const char *path, const struct utimbuf *times);
int vfs_access(const char *path, int amode);
int vfs_truncate(const char *path, off_t length);
int vfs_ftruncate(int fd, off_t length);
int vfs_mkdir(const char* name, mode_t mode);
int vfs_rmdir(const char* name);
vfs_dir_t* vfs_opendir(const char* name);
struct dirent* vfs_readdir(vfs_dir_t* pdir);
int vfs_readdir_r(vfs_dir_t* pdir, struct dirent* entry, struct dirent** out_dirent);
long vfs_telldir(vfs_dir_t* pdir);
void vfs_seekdir(vfs_dir_t* pdir, long loc);
void vfs_rewinddir(vfs_dir_t* pdir);
int vfs_closedir(vfs_dir_t* pdir);
#endif // VFS_SUPPORT_DIR

#ifdef VFS_SUPPORT_TERMIOS
int vfs_tcgetattr(int fd, struct termios *p);
int vfs_tcsetattr(int fd, int optional_actions, const struct termios *p);
int vfs_tcdrain(int fd);
int vfs_tcflush(int fd, int select);
int vfs_tcflow(int fd, int action);
pid_t vfs_tcgetsid(int fd);
int vfs_tcsendbreak(int fd, int duration);
#endif // VFS_SUPPORT_TERMIOS

/**
 * @brief Dump the existing VFS FDs data to FILE* fp.
 */
void vfs_dump_fds(FILE *fp);

/**
 * @brief Dump all registered FSs to the provided FILE*.
 */
void vfs_dump_registered_paths(FILE *fp);

#ifdef __cplusplus
}
#endif
