/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from ESP-IDF components/vfs/vfs.c and detached from the IDF
 * framework:
 * - No heap: every allocation that used heap_caps_malloc/calloc now comes
 *   from static pools guarded by bitmaps (see vfs_pool.h). Capacities are
 *   fixed at compile time via vfs_config.h.
 * - No RTOS: locking, select semaphore and logging go through the
 *   vfs_os_hook_t table installed with vfs_os_install_hooks().
 * - No newlib reent: plain errno is used; the _open_r-style syscall
 *   aliases live in vfs_calls.c behind the VFS_SYSCALL_RETARGET option.
 */

#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/time.h>
#include <unistd.h>

#include "vfs/vfs.h"
#include "vfs_internal.h"
#include "vfs_pool.h"
#include "vfs_os_priv.h"

/* Max number of VFS entries (registered filesystems) */
#if VFS_MAX_COUNT < 1
#error "VFS_MAX_COUNT must be at least 1"
#endif

#define TAG_VFS "vfs"

#define FD_TABLE_ENTRY_UNUSED (fd_table_t) { .permanent = false, .has_pending_close = false, .has_pending_select = false, .vfs_index = -1, .local_fd = 0 }

typedef uint16_t local_fd_t;
_Static_assert(MAX_FDS <= 0xffff, "file descriptor type too small");

typedef int16_t vfs_index_t;
_Static_assert(((uint32_t)1 << (sizeof(vfs_index_t) * 8 - 1)) >= VFS_MAX_COUNT, "VFS index type too small");
_Static_assert(((vfs_index_t) -1) < 0, "vfs_index_t must be a signed type");

typedef struct {
    bool permanent :1;
    bool has_pending_close :1;
    bool has_pending_select :1;
    uint8_t _reserved :5;
    vfs_index_t vfs_index;
    local_fd_t local_fd;
} fd_table_t;

#ifdef VFS_SUPPORT_SELECT
typedef struct {
    bool isset; // none or at least one bit is set in the following 3 fd sets
    fd_set readfds;
    fd_set writefds;
    fd_set errorfds;
} fds_triple_t;

/* One select() call needs per-VFS fd triples and per-VFS driver args. The
 * original callocs two arrays per call; here everything lives in one pooled
 * object so the number of concurrent select() calls is bounded at compile
 * time by VFS_SELECT_MAX_CONCURRENT. */
typedef struct {
    fds_triple_t triple[VFS_MAX_COUNT];
    void *driver_args[VFS_MAX_COUNT];
} vfs_select_ctx_t;

VFS_POOL_DECLARE(s_select, vfs_select_ctx_t, VFS_SELECT_MAX_CONCURRENT)
#endif // VFS_SUPPORT_SELECT

/* Deep-copy pools for the (minified) operation structures of non-statically
 * registered VFSes. Each registration allocates at most one slot from each
 * pool, so capacities of VFS_MAX_COUNT can never run out before the entry
 * table itself does. */
VFS_POOL_DECLARE(s_fsops, vfs_fs_ops_t, VFS_MAX_COUNT)
#ifdef VFS_SUPPORT_DIR
VFS_POOL_DECLARE(s_dir, vfs_dir_ops_t, VFS_MAX_COUNT)
#endif
#ifdef VFS_SUPPORT_TERMIOS
VFS_POOL_DECLARE(s_termios, vfs_termios_ops_t, VFS_MAX_COUNT)
#endif
#ifdef VFS_SUPPORT_SELECT
VFS_POOL_DECLARE(s_selops, vfs_select_ops_t, VFS_MAX_COUNT)
#endif

/* Directory stream handles (replacement of newlib DIR with dd_vfs_idx). */
#ifdef VFS_SUPPORT_DIR
typedef struct {
    bool used;
    vfs_index_t vfs_index;
    void *drv_dir;
} vfs_dir_stream_t;
VFS_POOL_DECLARE(s_dirstream, vfs_dir_stream_t, VFS_DIR_MAX)
#endif

const vfs_os_hook_t *g_vfs_os = NULL;
static bool s_initialized = false;

static vfs_entry_t s_vfs[VFS_MAX_COUNT] = { 0 };
static uint32_t s_vfs_bitmap[(VFS_MAX_COUNT + 31) / 32] = { 0 };
static size_t s_vfs_upper_bound = 0; // upper bound of indices in s_vfs which can be occupied by VFS entries; always equal to the index of the last non-empty entry + 1

static fd_table_t s_fd_table[MAX_FDS];

static void *s_vfs_lock = NULL;
static void *s_fd_table_lock = NULL;

static inline void table_lock(void *lock)
{
    vfs_os_mutex_lock(lock);
}

static inline void table_unlock(void *lock)
{
    vfs_os_mutex_unlock(lock);
}

vfs_err_t vfs_os_install_hooks(const vfs_os_hook_t *hooks)
{
    if (g_vfs_os != NULL) {
        return VFS_ERR_INVALID_STATE;
    }
    if (hooks == NULL) {
        return VFS_ERR_INVALID_ARG;
    }
    g_vfs_os = hooks;
    return VFS_OK;
}

vfs_err_t vfs_init(void)
{
    if (g_vfs_os == NULL) {
        return VFS_ERR_INVALID_STATE;
    }
    if (s_initialized) {
        return VFS_ERR_INVALID_STATE;
    }

    if (g_vfs_os->mutex_create) {
        s_vfs_lock = g_vfs_os->mutex_create();
        s_fd_table_lock = g_vfs_os->mutex_create();
        if (s_vfs_lock == NULL || s_fd_table_lock == NULL) {
            return VFS_ERR_NO_MEM;
        }
    }
    /* Without mutex hooks the library runs single-threaded and lock-free. */

    for (int i = 0; i < MAX_FDS; ++i) {
        s_fd_table[i] = FD_TABLE_ENTRY_UNUSED;
    }

#ifdef VFS_SUPPORT_SELECT
    VFS_POOL_INIT(s_select);
#endif
    VFS_POOL_INIT(s_fsops);
#ifdef VFS_SUPPORT_DIR
    VFS_POOL_INIT(s_dir);
    VFS_POOL_INIT(s_dirstream);
#endif
#ifdef VFS_SUPPORT_TERMIOS
    VFS_POOL_INIT(s_termios);
#endif
#ifdef VFS_SUPPORT_SELECT
    VFS_POOL_INIT(s_selops);
#endif

    s_vfs_upper_bound = 0;
    s_initialized = true;
    return VFS_OK;
}

static bool vfs_ready(void)
{
    return s_initialized;
}

static int vfs_get_free_index(void)
{
    for (int i = 0; i < VFS_MAX_COUNT; i++) {
        uint32_t bit = 1u << (i & 31);
        if ((s_vfs_bitmap[i >> 5] & bit) == 0) {
            return i;
        }
    }
    return -1;
}

static void vfs_free_fs_ops(vfs_fs_ops_t *vfs)
{
    // We can afford to cast away the const qualifier here, because we know that
    // we allocated the struct from a pool and therefore it is safe.
#ifdef VFS_SUPPORT_DIR
    s_dir_free((vfs_dir_ops_t *)vfs->dir);
#endif

#ifdef VFS_SUPPORT_TERMIOS
    s_termios_free((vfs_termios_ops_t *)vfs->termios);
#endif

#ifdef VFS_SUPPORT_SELECT
    s_selops_free((vfs_select_ops_t *)vfs->select);
#endif

    s_fsops_free(vfs);
}

static void vfs_free_entry(vfs_entry_t *entry)
{
    if (entry == NULL) {
        return;
    }

    if (!(entry->flags & VFS_FLAG_STATIC)) {
        vfs_free_fs_ops((vfs_fs_ops_t *)entry->vfs); // const cast, but we know it's not static from the flag
    }

    uint32_t bit = 1u << (entry->offset & 31);
    s_vfs_bitmap[entry->offset >> 5] &= ~bit;
    memset(entry, 0, sizeof(*entry));
}

typedef struct {
#ifdef VFS_SUPPORT_DIR
    vfs_dir_ops_t *dir;
#endif
#ifdef VFS_SUPPORT_TERMIOS
    vfs_termios_ops_t *termios;
#endif
#ifdef VFS_SUPPORT_SELECT
    vfs_select_ops_t *select;
#endif
} vfs_component_proxy_t;

static void free_proxy_members(vfs_component_proxy_t *proxy) {
#ifdef VFS_SUPPORT_DIR
    s_dir_free(proxy->dir);
#endif
#ifdef VFS_SUPPORT_TERMIOS
    s_termios_free(proxy->termios);
#endif
#ifdef VFS_SUPPORT_SELECT
    s_selops_free(proxy->select);
#endif
}

static vfs_fs_ops_t *vfs_minify_vfs(const vfs_ops_t * const vfs, vfs_component_proxy_t proxy) {
    assert(vfs != NULL);

#ifdef VFS_SUPPORT_DIR
    // If the dir functions are not implemented, we don't need to convert them
    if (proxy.dir != NULL) {
        vfs_dir_ops_t tmp = {
            .stat = vfs->stat,
            .link = vfs->link,
            .unlink = vfs->unlink,
            .rename = vfs->rename,
            .opendir = vfs->opendir,
            .readdir = vfs->readdir,
            .readdir_r = vfs->readdir_r,
            .telldir = vfs->telldir,
            .seekdir = vfs->seekdir,
            .closedir = vfs->closedir,
            .mkdir = vfs->mkdir,
            .rmdir = vfs->rmdir,
            .access = vfs->access,
            .truncate = vfs->truncate,
            .ftruncate = vfs->ftruncate,
            .utime = vfs->utime,
        };

        memcpy(proxy.dir, &tmp, sizeof(vfs_dir_ops_t));
    }
#endif // VFS_SUPPORT_DIR

#ifdef VFS_SUPPORT_TERMIOS
    // If the termios functions are not implemented, we don't need to convert them
    if (proxy.termios != NULL) {
        vfs_termios_ops_t tmp = {
            .tcsetattr = vfs->tcsetattr,
            .tcgetattr = vfs->tcgetattr,
            .tcdrain = vfs->tcdrain,
            .tcflush = vfs->tcflush,
            .tcflow = vfs->tcflow,
            .tcgetsid = vfs->tcgetsid,
            .tcsendbreak = vfs->tcsendbreak,
        };

        memcpy(proxy.termios, &tmp, sizeof(vfs_termios_ops_t));
    }
#endif // VFS_SUPPORT_TERMIOS

#ifdef VFS_SUPPORT_SELECT
    // If the select functions are not implemented, we don't need to convert them
    if (proxy.select != NULL) {
        vfs_select_ops_t tmp = {
            .start_select = vfs->start_select,
            .socket_select = vfs->socket_select,
            .stop_socket_select = vfs->stop_socket_select,
            .stop_socket_select_isr = vfs->stop_socket_select_isr,
            .get_socket_select_semaphore = vfs->get_socket_select_semaphore,
            .end_select = vfs->end_select,
        };

        memcpy(proxy.select, &tmp, sizeof(vfs_select_ops_t));
    }
#endif // VFS_SUPPORT_SELECT

    vfs_fs_ops_t tmp = {
        .write = vfs->write,
        .lseek = vfs->lseek,
        .read = vfs->read,
        .pread = vfs->pread,
        .pwrite = vfs->pwrite,
        .open = vfs->open,
        .close = vfs->close,
        .fstat = vfs->fstat,
        .fcntl = vfs->fcntl,
        .ioctl = vfs->ioctl,
        .fsync = vfs->fsync,
#ifdef VFS_SUPPORT_DIR
        .dir = proxy.dir,
#endif
#ifdef VFS_SUPPORT_TERMIOS
        .termios = proxy.termios,
#endif
#ifdef VFS_SUPPORT_SELECT
        .select = proxy.select,
#endif
    };

    vfs_fs_ops_t *out = s_fsops_alloc();
    if (out == NULL) {
        return NULL;
    }

    // Doing this is the only way to correctly initialize const members of a struct according to C standard
    memcpy(out, &tmp, sizeof(vfs_fs_ops_t));

    return out;
}


static vfs_fs_ops_t* vfs_duplicate_fs_ops(const vfs_fs_ops_t *orig) {
    vfs_component_proxy_t proxy = {};

#ifdef VFS_SUPPORT_DIR
    if (orig->dir != NULL) {
        proxy.dir = s_dir_alloc();
        if (proxy.dir == NULL) {
            goto fail;
        }
        memcpy(proxy.dir, orig->dir, sizeof(vfs_dir_ops_t));
    }
#endif

#ifdef VFS_SUPPORT_TERMIOS
    if (orig->termios != NULL) {
        proxy.termios = s_termios_alloc();
        if (proxy.termios == NULL) {
            goto fail;
        }
        memcpy(proxy.termios, orig->termios, sizeof(vfs_termios_ops_t));
    }
#endif

#ifdef VFS_SUPPORT_SELECT
    if (orig->select != NULL) {
        proxy.select = s_selops_alloc();
        if (proxy.select == NULL) {
            goto fail;
        }
        memcpy(proxy.select, orig->select, sizeof(vfs_select_ops_t));
    }
#endif

    // This tediousness is required because of const members
    vfs_fs_ops_t tmp = {
        .write = orig->write,
        .lseek = orig->lseek,
        .read = orig->read,
        .pread = orig->pread,
        .pwrite = orig->pwrite,
        .open = orig->open,
        .close = orig->close,
        .fstat = orig->fstat,
        .fcntl = orig->fcntl,
        .ioctl = orig->ioctl,
        .fsync = orig->fsync,
#ifdef VFS_SUPPORT_DIR
        .dir = proxy.dir,
#endif
#ifdef VFS_SUPPORT_TERMIOS
        .termios = proxy.termios,
#endif
#ifdef VFS_SUPPORT_SELECT
        .select = proxy.select,
#endif
    };

    vfs_fs_ops_t *out = s_fsops_alloc();
    if (out == NULL) {
        goto fail;
    }

    memcpy(out, &tmp, sizeof(vfs_fs_ops_t));

    return out;

fail:
    free_proxy_members(&proxy);
    return NULL;
}

static vfs_err_t vfs_make_fs_ops(const vfs_ops_t *vfs, vfs_fs_ops_t **min) {
    if (vfs == NULL) {
        VFS_LOGE(TAG_VFS, "Cannot minify NULL VFS");
        return VFS_ERR_INVALID_ARG;
    }

    if (min == NULL) {
        VFS_LOGE(TAG_VFS, "Cannot minify VFS to NULL");
        return VFS_ERR_INVALID_ARG;
    }

    vfs_component_proxy_t proxy = {};

#ifdef VFS_SUPPORT_DIR
    const bool skip_dir =
        vfs->stat == NULL &&
        vfs->link == NULL &&
        vfs->unlink == NULL &&
        vfs->rename == NULL &&
        vfs->opendir == NULL &&
        vfs->readdir == NULL &&
        vfs->readdir_r == NULL &&
        vfs->telldir == NULL &&
        vfs->seekdir == NULL &&
        vfs->closedir == NULL &&
        vfs->mkdir == NULL &&
        vfs->rmdir == NULL &&
        vfs->access == NULL &&
        vfs->truncate == NULL &&
        vfs->ftruncate == NULL &&
        vfs->utime == NULL;

    if (!skip_dir) {
        proxy.dir = s_dir_alloc();
        if (proxy.dir == NULL) {
            goto fail;
        }
    }
#endif

#ifdef VFS_SUPPORT_TERMIOS
    const bool skip_termios =
        vfs->tcsetattr == NULL &&
        vfs->tcgetattr == NULL &&
        vfs->tcdrain == NULL &&
        vfs->tcflush == NULL &&
        vfs->tcflow == NULL &&
        vfs->tcgetsid == NULL &&
        vfs->tcsendbreak == NULL;

    if (!skip_termios) {
        proxy.termios = s_termios_alloc();
        if (proxy.termios == NULL) {
            goto fail;
        }
    }
#endif

#ifdef VFS_SUPPORT_SELECT
    const bool skip_select =
        vfs->start_select == NULL &&
        vfs->socket_select == NULL &&
        vfs->stop_socket_select == NULL &&
        vfs->stop_socket_select_isr == NULL &&
        vfs->get_socket_select_semaphore == NULL &&
        vfs->end_select == NULL;

    if (!skip_select) {
        proxy.select = s_selops_alloc();
        if (proxy.select == NULL) {
            goto fail;
        }
    }
#endif

    vfs_fs_ops_t *main = vfs_minify_vfs(vfs, proxy);
    if (main == NULL) {
        goto fail;
    }

    *min = main;
    return VFS_OK;

fail:

    free_proxy_members(&proxy);
    return VFS_ERR_NO_MEM;
}

static bool is_path_prefix_valid(const char *path, size_t length) {
    return (length >= 2)
        && (length <= VFS_PATH_MAX)
        && (path[0] == '/')
        && (path[length - 1] != '/');
}

static vfs_err_t vfs_register_fs_common(
    const char *base_path,
    const vfs_fs_ops_t *vfs,
    int flags,
    void *ctx,
    int *vfs_index)
{
    if (!vfs_ready()) {
        return VFS_ERR_INVALID_STATE;
    }

    if (vfs == NULL) {
        VFS_LOGE(TAG_VFS, "VFS is NULL");
        return VFS_ERR_INVALID_ARG;
    }

    size_t base_path_len = 0;
    const char *_base_path = "";

    if (base_path != NULL) {
        base_path_len = strlen(base_path);
        _base_path = base_path;

        if (base_path_len != 0 && !is_path_prefix_valid(base_path, base_path_len)) {
            VFS_LOGE(TAG_VFS, "Invalid path prefix");
            return VFS_ERR_INVALID_ARG;
        }
    }

    table_lock(s_vfs_lock);

    int index = vfs_get_free_index();
    if (index < 0) { // Check for free slot before doing any other work
        table_unlock(s_vfs_lock);
        return VFS_ERR_NO_MEM;
    }

    vfs_entry_t *entry = &s_vfs[index];

    s_vfs_bitmap[index >> 5] |= 1u << (index & 31);
    if ((size_t) index == s_vfs_upper_bound) {
        s_vfs_upper_bound++;
    }

    entry->path_prefix_len = base_path == NULL ? LEN_PATH_PREFIX_IGNORED : base_path_len;
    entry->vfs = vfs;
    entry->ctx = ctx;
    entry->offset = index;
    entry->flags = flags;

    memcpy(entry->path_prefix, _base_path, base_path_len + 1);

    if (vfs_index) {
        *vfs_index = index;
    }

    table_unlock(s_vfs_lock);
    return VFS_OK;
}

vfs_err_t vfs_register_fs(const char* base_path, const vfs_fs_ops_t* vfs, int flags, void* ctx)
{
    if (!vfs_ready()) {
        return VFS_ERR_INVALID_STATE;
    }

    if (vfs == NULL) {
        VFS_LOGE(TAG_VFS, "VFS is NULL");
        return VFS_ERR_INVALID_ARG;
    }

    if (base_path == NULL) {
        VFS_LOGE(TAG_VFS, "base_path cannot be null");
        return VFS_ERR_INVALID_ARG;
    }

    if ((flags & VFS_FLAG_STATIC)) {
        return vfs_register_fs_common(base_path, vfs, flags, ctx, NULL);
    }

    vfs_fs_ops_t *_vfs = vfs_duplicate_fs_ops(vfs);
    if (_vfs == NULL) {
        return VFS_ERR_NO_MEM;
    }

    vfs_err_t ret = vfs_register_fs_common(base_path, _vfs, flags, ctx, NULL);
    if (ret != VFS_OK) {
        vfs_free_fs_ops(_vfs);
        return ret;
    }

    return VFS_OK;
}

vfs_err_t vfs_register_common(const char* base_path, size_t len, const vfs_ops_t* vfs, void* ctx, int *vfs_index)
{
    if (!vfs_ready()) {
        return VFS_ERR_INVALID_STATE;
    }

    if (vfs == NULL) {
        VFS_LOGE(TAG_VFS, "VFS is NULL");
        return VFS_ERR_INVALID_ARG;
    }

    if (vfs->flags & VFS_FLAG_STATIC) {
        VFS_LOGE(TAG_VFS, "VFS_FLAG_STATIC is not supported for vfs_ops_t, use vfs_register_fs instead");
        return VFS_ERR_INVALID_ARG;
    }

    if (len != LEN_PATH_PREFIX_IGNORED) {
        if (base_path == NULL) {
            VFS_LOGE(TAG_VFS, "Path prefix cannot be NULL");
            return VFS_ERR_INVALID_ARG;
        }

        // This is for backwards compatibility
        if (strlen(base_path) != len) {
            VFS_LOGE(TAG_VFS, "Mismatch between real and given path prefix lengths.");
            return VFS_ERR_INVALID_ARG;
        }
    } else {
        // New API expects NULL in this case
        base_path = NULL;
    }

    vfs_fs_ops_t *_vfs = NULL;
    vfs_err_t ret = vfs_make_fs_ops(vfs, &_vfs);
    if (ret != VFS_OK) {
        return ret;
    }

    ret = vfs_register_fs_common(base_path, _vfs, vfs->flags, ctx, vfs_index);
    if (ret != VFS_OK) {
        vfs_free_fs_ops(_vfs);
        return ret;
    }

    return VFS_OK;
}

vfs_err_t vfs_register(const char* base_path, const vfs_ops_t* vfs, void* ctx)
{
    return vfs_register_common(base_path, strlen(base_path), vfs, ctx, NULL);
}

vfs_err_t vfs_register_fd_range(const vfs_ops_t *vfs, void *ctx, int min_fd, int max_fd)
{
    if (!vfs_ready()) {
        return VFS_ERR_INVALID_STATE;
    }

    if (min_fd < 0 || max_fd < 0 || min_fd > MAX_FDS || max_fd > MAX_FDS || min_fd > max_fd) {
        VFS_LOGD(TAG_VFS, "Invalid arguments: vfs_register_fd_range(%p, %p, %d, %d)", (void *) vfs, ctx, min_fd, max_fd);
        return VFS_ERR_INVALID_ARG;
    }

    int index = 0;
    vfs_err_t ret = vfs_register_common("", LEN_PATH_PREFIX_IGNORED, vfs, ctx, &index);

    if (ret == VFS_OK) {
        table_lock(s_fd_table_lock);
        for (int i = min_fd; i < max_fd; ++i) {
            if (s_fd_table[i].vfs_index != -1) {
                vfs_free_entry(&s_vfs[index]);
                for (int j = min_fd; j < i; ++j) {
                    if (s_fd_table[j].vfs_index == index) {
                        s_fd_table[j] = FD_TABLE_ENTRY_UNUSED;
                    }
                }
                table_unlock(s_fd_table_lock);
                VFS_LOGW(TAG_VFS, "vfs_register_fd_range cannot set fd %d (used by other VFS)", i);
                return VFS_ERR_INVALID_ARG;
            }
            s_fd_table[i].permanent = true;
            s_fd_table[i].vfs_index = index;
            s_fd_table[i].local_fd = i;
        }
        table_unlock(s_fd_table_lock);

        VFS_LOGD(TAG_VFS, "vfs_register_fd_range is successful for range <%d; %d) and VFS ID %d", min_fd, max_fd, index);
    }

    return ret;
}

vfs_err_t vfs_register_fs_with_id(const vfs_fs_ops_t *vfs, int flags, void *ctx, vfs_id_t *vfs_id)
{
    if (vfs_id == NULL) {
        return VFS_ERR_INVALID_ARG;
    }

    *vfs_id = -1;
    return vfs_register_fs_common(NULL, vfs, flags, ctx, vfs_id);
}

vfs_err_t vfs_register_with_id(const vfs_ops_t *vfs, void *ctx, vfs_id_t *vfs_id)
{
    if (vfs_id == NULL) {
        return VFS_ERR_INVALID_ARG;
    }

    *vfs_id = -1;
    return vfs_register_common("", LEN_PATH_PREFIX_IGNORED, vfs, ctx, vfs_id);
}

vfs_err_t vfs_unregister_with_id(vfs_id_t vfs_id)
{
    if (!vfs_ready()) {
        return VFS_ERR_INVALID_STATE;
    }

    if (vfs_id < 0 || vfs_id >= VFS_MAX_COUNT || !(s_vfs_bitmap[vfs_id >> 5] & (1u << (vfs_id & 31)))) {
        return VFS_ERR_INVALID_ARG;
    }

    vfs_entry_t* vfs = &s_vfs[vfs_id];
    table_lock(s_vfs_lock);
    vfs_free_entry(vfs);
    table_unlock(s_vfs_lock);

    table_lock(s_fd_table_lock);
    // Delete all references from the FD lookup-table
    for (int j = 0; j < MAX_FDS; ++j) {
        if (s_fd_table[j].vfs_index == vfs_id) {
            s_fd_table[j] = FD_TABLE_ENTRY_UNUSED;
        }
    }
    table_unlock(s_fd_table_lock);

    while (s_vfs_upper_bound > 0 && !(s_vfs_bitmap[s_vfs_upper_bound - 1] & (1u << ((s_vfs_upper_bound - 1) & 31)))) { // Move the upper bound down if we just removed the last entry
        s_vfs_upper_bound--;
    }

    return VFS_OK;

}

vfs_err_t vfs_unregister_fs_with_id(vfs_id_t vfs_id)
{
    return vfs_unregister_with_id(vfs_id);
}

vfs_err_t vfs_unregister(const char* base_path)
{
    const size_t base_path_len = strlen(base_path);
    for (size_t i = 0; i < s_vfs_upper_bound; ++i) {
        vfs_entry_t* vfs = &s_vfs[i];
        if (!(s_vfs_bitmap[i >> 5] & (1u << (i & 31)))) {
            continue;
        }
        if (base_path_len == vfs->path_prefix_len &&
                memcmp(base_path, vfs->path_prefix, vfs->path_prefix_len) == 0) {
            return vfs_unregister_with_id((vfs_id_t) i);
        }
    }
    return VFS_ERR_INVALID_STATE;
}

vfs_err_t vfs_unregister_fs(const char* base_path)
{
    return vfs_unregister(base_path);
}

vfs_err_t vfs_register_fd(vfs_id_t vfs_id, int *fd)
{
    return vfs_register_fd_with_local_fd(vfs_id, -1, true, fd);
}

vfs_err_t vfs_register_fd_with_local_fd(vfs_id_t vfs_id, int local_fd, bool permanent, int *fd)
{
    if (!vfs_ready()) {
        return VFS_ERR_INVALID_STATE;
    }

    if (vfs_id < 0 || (size_t) vfs_id >= s_vfs_upper_bound || fd == NULL) {
        VFS_LOGD(TAG_VFS, "Invalid arguments for vfs_register_fd_with_local_fd(%d, %d, %d, %p)",
                 vfs_id, local_fd, permanent, (void *) fd);
        return VFS_ERR_INVALID_ARG;
    }

    vfs_err_t ret = VFS_ERR_NO_MEM;
    table_lock(s_fd_table_lock);
    for (int i = 0; i < MAX_FDS; ++i) {
        if (s_fd_table[i].vfs_index == -1) {
            s_fd_table[i].permanent = permanent;
            s_fd_table[i].vfs_index = vfs_id;
            if (local_fd >= 0) {
                s_fd_table[i].local_fd = local_fd;
            } else {
                s_fd_table[i].local_fd = i;
            }
            *fd = i;
            ret = VFS_OK;
            break;
        }
    }
    table_unlock(s_fd_table_lock);

    VFS_LOGD(TAG_VFS, "vfs_register_fd_with_local_fd(%d, %d, %d, 0x%p) finished with %s",
             vfs_id, local_fd, permanent, fd, vfs_err_to_name(ret));

    return ret;
}

vfs_err_t vfs_unregister_fd(vfs_id_t vfs_id, int fd)
{
    vfs_err_t ret = VFS_ERR_INVALID_ARG;

    if (vfs_id < 0 || (size_t) vfs_id >= s_vfs_upper_bound || fd < 0 || fd >= MAX_FDS) {
        VFS_LOGD(TAG_VFS, "Invalid arguments for vfs_unregister_fd(%d, %d)", vfs_id, fd);
        return ret;
    }

    table_lock(s_fd_table_lock);
    fd_table_t *item = s_fd_table + fd;
    if (item->permanent == true && item->vfs_index == vfs_id && item->local_fd == fd) {
        *item = FD_TABLE_ENTRY_UNUSED;
        ret = VFS_OK;
    }
    table_unlock(s_fd_table_lock);

    VFS_LOGD(TAG_VFS, "vfs_unregister_fd(%d, %d) finished with %s", vfs_id, fd, vfs_err_to_name(ret));

    return ret;
}

void vfs_dump_fds(FILE *fp)
{
    const vfs_entry_t* vfs;
    fprintf(fp, "------------------------------------------------------\n");
    fprintf(fp, "<VFS Path Prefix>-<FD seen by App>-<FD seen by driver>\n");
    fprintf(fp, "------------------------------------------------------\n");
    table_lock(s_fd_table_lock);
    for (int index = 0; index < MAX_FDS; index++) {
        if (s_fd_table[index].vfs_index != -1) {
            vfs = &s_vfs[s_fd_table[index].vfs_index];
            if (strcmp(vfs->path_prefix, "")) {
                fprintf(fp, "(%s) - 0x%x - 0x%x\n", vfs->path_prefix, index, s_fd_table[index].local_fd);
            } else {
                fprintf(fp, "(socket) - 0x%x - 0x%x\n", index, s_fd_table[index].local_fd);
            }
        }
    }
    table_unlock(s_fd_table_lock);
}

void vfs_dump_registered_paths(FILE *fp)
{
    fprintf(fp, "------------------------------------------------------\n");
    fprintf(fp, "<index>:<VFS Path Prefix> -> <VFS entry>\n");
    fprintf(fp, "------------------------------------------------------\n");
    for (size_t i = 0; i < VFS_MAX_COUNT; ++i) {
        bool used = s_vfs_bitmap[i >> 5] & (1u << (i & 31));
        fprintf(
            fp,
            "%d:%s -> %p\n",
            (int) i,
            used ? s_vfs[i].path_prefix : "NULL",
            used ? (void *) s_vfs[i].vfs : NULL
        );
    }
}

const vfs_entry_t *get_vfs_for_index(int index)
{
    if (index < 0 || index >= VFS_MAX_COUNT) {
        return NULL;
    }
    if (!(s_vfs_bitmap[index >> 5] & (1u << (index & 31)))) {
        return NULL;
    }
    return &s_vfs[index];
}

static inline bool fd_valid(int fd)
{
    return (fd < MAX_FDS) && (fd >= 0);
}

static const vfs_entry_t *get_vfs_for_fd(int fd)
{
    const vfs_entry_t *vfs = NULL;
    if (fd_valid(fd)) {
        const int index = s_fd_table[fd].vfs_index; // single read -> no locking is required
        vfs = get_vfs_for_index(index);
    }
    return vfs;
}

static inline int get_local_fd(const vfs_entry_t *vfs, int fd)
{
    int local_fd = -1;

    if (vfs && fd_valid(fd)) {
        local_fd = s_fd_table[fd].local_fd; // single read -> no locking is required
    }

    return local_fd;
}

static const char* translate_path(const vfs_entry_t* vfs, const char* src_path)
{
    assert(strncmp(src_path, vfs->path_prefix, vfs->path_prefix_len) == 0);
    if (strlen(src_path) == vfs->path_prefix_len) {
        // special case when src_path matches the path prefix exactly
        return "/";
    }
    return src_path + vfs->path_prefix_len;
}

const vfs_entry_t* get_vfs_for_path(const char* path)
{
    const vfs_entry_t* best_match = NULL;
    ssize_t best_match_prefix_len = -1;
    size_t len = strlen(path);
    for (size_t i = 0; i < s_vfs_upper_bound; ++i) {
        const vfs_entry_t* vfs = &s_vfs[i];
        if (!(s_vfs_bitmap[i >> 5] & (1u << (i & 31))) || vfs->path_prefix_len == LEN_PATH_PREFIX_IGNORED) {
            continue;
        }
        // match path prefix
        if (len < vfs->path_prefix_len ||
            memcmp(path, vfs->path_prefix, vfs->path_prefix_len) != 0) {
            continue;
        }
        // this is the default VFS and we don't have a better match yet.
        if (vfs->path_prefix_len == 0 && !best_match) {
            best_match = vfs;
            continue;
        }
        // if path is not equal to the prefix, expect to see a path separator
        // i.e. don't match "/data" prefix for "/data1/foo.txt" path
        if (len > vfs->path_prefix_len &&
                path[vfs->path_prefix_len] != '/') {
            continue;
        }
        // Out of all matching path prefixes, select the longest one;
        // i.e. if "/dev" and "/dev/uart" both match, for "/dev/uart/1" path,
        // choose "/dev/uart",
        // This causes all s_vfs_upper_bound VFS entries to be scanned when opening
        // a file by name. This can be optimized by introducing a table for
        // FS search order, sorted so that longer prefixes are checked first.
        if (best_match_prefix_len < (ssize_t) vfs->path_prefix_len) {
            best_match_prefix_len = (ssize_t) vfs->path_prefix_len;
            best_match = vfs;
        }
    }
    return best_match;
}

/*
 * Using huge multi-line macros is never nice, but in this case
 * the only alternative is to repeat this chunk of code (with different function names)
 * for each syscall being implemented. Given that this define is contained within a single
 * file, this looks like a good tradeoff.
 *
 * First we check if syscall is implemented by VFS (corresponding member is not NULL),
 * then call the right flavor of the method (e.g. open or open_p) depending on
 * VFS_FLAG_CONTEXT_PTR flag. If VFS_FLAG_CONTEXT_PTR is set, context is passed
 * in as first argument and _p variant is used for the call.
 * It is enough to check just one of them for NULL, as both variants are part of a union.
 */
#define CHECK_AND_CALL(ret, pvfs, func, ...) \
    if (pvfs->vfs->func == NULL) { \
        errno = ENOSYS; \
        return -1; \
    } \
    if (pvfs->flags & VFS_FLAG_CONTEXT_PTR) { \
        ret = (*pvfs->vfs->func ## _p)(pvfs->ctx, __VA_ARGS__); \
    } else { \
        ret = (*pvfs->vfs->func)(__VA_ARGS__);\
    }

#define CHECK_AND_CALL_SUBCOMPONENT(ret, pvfs, component, func, ...) \
    if (pvfs->vfs->component == NULL || pvfs->vfs->component->func == NULL) { \
        errno = ENOSYS; \
        return -1; \
    } \
    if (pvfs->flags & VFS_FLAG_CONTEXT_PTR) { \
        ret = (*pvfs->vfs->component->func ## _p)(pvfs->ctx, __VA_ARGS__); \
    } else { \
        ret = (*pvfs->vfs->component->func)(__VA_ARGS__);\
    }

#define CHECK_AND_CALLV(pvfs, func, ...) \
    if (pvfs->vfs->func == NULL) { \
        errno = ENOSYS; \
        return; \
    } \
    if (pvfs->flags & VFS_FLAG_CONTEXT_PTR) { \
        (*pvfs->vfs->func ## _p)(pvfs->ctx, __VA_ARGS__); \
    } else { \
        (*pvfs->vfs->func)(__VA_ARGS__);\
    }

#define CHECK_AND_CALL_SUBCOMPONENTV(pvfs, component, func, ...) \
    if (pvfs->vfs->component == NULL || pvfs->vfs->component->func == NULL) { \
        errno = ENOSYS; \
        return; \
    } \
    if (pvfs->flags & VFS_FLAG_CONTEXT_PTR) { \
        (*pvfs->vfs->component->func ## _p)(pvfs->ctx, __VA_ARGS__); \
    } else { \
        (*pvfs->vfs->component->func)(__VA_ARGS__);\
    }

#define CHECK_AND_CALLP(ret, pvfs, func, ...) \
    if (pvfs->vfs->func == NULL) { \
        errno = ENOSYS; \
        return NULL; \
    } \
    if (pvfs->flags & VFS_FLAG_CONTEXT_PTR) { \
        ret = (*pvfs->vfs->func ## _p)(pvfs->ctx, __VA_ARGS__); \
    } else { \
        ret = (*pvfs->vfs->func)(__VA_ARGS__);\
    }

#define CHECK_AND_CALL_SUBCOMPONENTP(ret, pvfs, component, func, ...) \
    if (pvfs->vfs->component == NULL || pvfs->vfs->component->func == NULL) { \
        errno = ENOSYS; \
        return NULL; \
    } \
    if (pvfs->flags & VFS_FLAG_CONTEXT_PTR) { \
        ret = (*pvfs->vfs->component->func ## _p)(pvfs->ctx, __VA_ARGS__); \
    } else { \
        ret = (*pvfs->vfs->component->func)(__VA_ARGS__);\
    }

#define CHECK_VFS_READONLY_FLAG(flags) \
    if (flags & VFS_FLAG_READONLY_FS) { \
        errno = EROFS; \
        return -1; \
    }

int vfs_open(const char * path, int flags, int mode)
{
    const vfs_entry_t *vfs = get_vfs_for_path(path);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }

    int acc_mode = flags & O_ACCMODE;
    int ro_filesystem = vfs->flags & VFS_FLAG_READONLY_FS;
    if (acc_mode != O_RDONLY && ro_filesystem) {
        errno = EROFS;
        return -1;
    }

    const char *path_within_vfs = translate_path(vfs, path);
    int fd_within_vfs;
    CHECK_AND_CALL(fd_within_vfs, vfs, open, path_within_vfs, flags, mode);
    if (fd_within_vfs >= 0) {
        table_lock(s_fd_table_lock);
        for (int i = 0; i < MAX_FDS; ++i) {
            if (s_fd_table[i].vfs_index == -1) {
                s_fd_table[i].permanent = false;
                s_fd_table[i].vfs_index = vfs->offset;
                s_fd_table[i].local_fd = fd_within_vfs;
                table_unlock(s_fd_table_lock);
                return i;
            }
        }
        table_unlock(s_fd_table_lock);
        int ret;
        CHECK_AND_CALL(ret, vfs, close, fd_within_vfs);
        (void) ret; // remove "set but not used" warning
        errno = ENOMEM;
        return -1;
    }
    return -1;
}

ssize_t vfs_write(int fd, const void * data, size_t size)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    ssize_t ret;
    CHECK_AND_CALL(ret, vfs, write, local_fd, data, size);
    return ret;
}

off_t vfs_lseek(int fd, off_t size, int mode)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    off_t ret;
    CHECK_AND_CALL(ret, vfs, lseek, local_fd, size, mode);
    return ret;
}

ssize_t vfs_read(int fd, void * dst, size_t size)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    ssize_t ret;
    CHECK_AND_CALL(ret, vfs, read, local_fd, dst, size);
    return ret;
}

ssize_t vfs_pread(int fd, void *dst, size_t size, off_t offset)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    ssize_t ret;
    CHECK_AND_CALL(ret, vfs, pread, local_fd, dst, size, offset);
    return ret;
}

ssize_t vfs_pwrite(int fd, const void *src, size_t size, off_t offset)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    ssize_t ret;
    CHECK_AND_CALL(ret, vfs, pwrite, local_fd, src, size, offset);
    return ret;
}

int vfs_close(int fd)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL(ret, vfs, close, local_fd);

    table_lock(s_fd_table_lock);
    if (!s_fd_table[fd].permanent) {
        if (s_fd_table[fd].has_pending_select) {
            s_fd_table[fd].has_pending_close = true;
        } else {
            s_fd_table[fd] = FD_TABLE_ENTRY_UNUSED;
        }
    }
    table_unlock(s_fd_table_lock);
    return ret;
}

int vfs_fstat(int fd, struct stat * st)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL(ret, vfs, fstat, local_fd, st);
    return ret;
}

int vfs_fcntl(int fd, int cmd, int arg)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL(ret, vfs, fcntl, local_fd, cmd, arg);
    return ret;
}

int vfs_ioctl_valist(int fd, int cmd, va_list args)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }

    if (vfs->vfs->ioctl == NULL) {
        errno = ENOSYS;
        return -1;
    }

    if (vfs->flags & VFS_FLAG_CONTEXT_PTR) {
        return (*vfs->vfs->ioctl_p)(vfs->ctx, local_fd, cmd, args);
    }
    return (*vfs->vfs->ioctl)(local_fd, cmd, args);
}

int vfs_ioctl(int fd, int cmd, ...)
{
    va_list args;
    va_start(args, cmd);
    const int ret = vfs_ioctl_valist(fd, cmd, args);
    va_end(args);
    return ret;
}

int vfs_fsync(int fd)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL(ret, vfs, fsync, local_fd);
    return ret;
}

#ifdef VFS_SUPPORT_DIR

int vfs_stat(const char * path, struct stat * st)
{
    const vfs_entry_t* vfs = get_vfs_for_path(path);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }
    const char* path_within_vfs = translate_path(vfs, path);
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, stat, path_within_vfs, st);
    return ret;
}

int vfs_utime(const char *path, const struct utimbuf *times)
{
    int ret;
    const vfs_entry_t* vfs = get_vfs_for_path(path);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }
    const char* path_within_vfs = translate_path(vfs, path);
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, utime, path_within_vfs, times);
    return ret;
}

int vfs_link(const char* n1, const char* n2)
{
    const vfs_entry_t* vfs = get_vfs_for_path(n1);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }
    const vfs_entry_t* vfs2 = get_vfs_for_path(n2);
    if (vfs != vfs2) {
        errno = EXDEV;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs2->flags);

    const char* path1_within_vfs = translate_path(vfs, n1);
    const char* path2_within_vfs = translate_path(vfs, n2);
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, link, path1_within_vfs, path2_within_vfs);
    return ret;
}

int vfs_unlink(const char *path)
{
    const vfs_entry_t* vfs = get_vfs_for_path(path);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs->flags);

    const char* path_within_vfs = translate_path(vfs, path);
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, unlink, path_within_vfs);
    return ret;
}

int vfs_rename(const char *src, const char *dst)
{
    const vfs_entry_t* vfs = get_vfs_for_path(src);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs->flags);

    const vfs_entry_t* vfs_dst = get_vfs_for_path(dst);
    if (vfs != vfs_dst) {
        errno = EXDEV;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs_dst->flags);

    const char* src_within_vfs = translate_path(vfs, src);
    const char* dst_within_vfs = translate_path(vfs, dst);
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, rename, src_within_vfs, dst_within_vfs);
    return ret;
}

vfs_dir_t* vfs_opendir(const char* name)
{
    const vfs_entry_t* vfs = get_vfs_for_path(name);
    if (vfs == NULL) {
        errno = ENOENT;
        return NULL;
    }
    const char* path_within_vfs = translate_path(vfs, name);
    void* drv_dir;
    CHECK_AND_CALL_SUBCOMPONENTP(drv_dir, vfs, dir, opendir, path_within_vfs);
    if (drv_dir == NULL) {
        return NULL;
    }

    vfs_dir_stream_t *stream = s_dirstream_alloc();
    if (stream == NULL) {
        if (vfs->vfs->dir != NULL && vfs->vfs->dir->closedir != NULL) {
            int ret;
            if (vfs->flags & VFS_FLAG_CONTEXT_PTR) {
                ret = (*vfs->vfs->dir->closedir_p)(vfs->ctx, drv_dir);
            } else {
                ret = (*vfs->vfs->dir->closedir)(drv_dir);
            }
            (void) ret;
        }
        errno = ENOMEM;
        return NULL;
    }
    stream->vfs_index = vfs->offset;
    stream->drv_dir = drv_dir;
    return (vfs_dir_t *) stream;
}

struct dirent* vfs_readdir(vfs_dir_t* pdir)
{
    vfs_dir_stream_t *stream = (vfs_dir_stream_t *) pdir;
    const vfs_entry_t* vfs = get_vfs_for_index(stream->vfs_index);
    if (vfs == NULL) {
        errno = EBADF;
        return NULL;
    }
    struct dirent* ret;
    CHECK_AND_CALL_SUBCOMPONENTP(ret, vfs, dir, readdir, stream->drv_dir);
    return ret;
}

int vfs_readdir_r(vfs_dir_t* pdir, struct dirent* entry, struct dirent** out_dirent)
{
    vfs_dir_stream_t *stream = (vfs_dir_stream_t *) pdir;
    const vfs_entry_t* vfs = get_vfs_for_index(stream->vfs_index);
    if (vfs == NULL) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, readdir_r, stream->drv_dir, entry, out_dirent);
    return ret;
}

long vfs_telldir(vfs_dir_t* pdir)
{
    vfs_dir_stream_t *stream = (vfs_dir_stream_t *) pdir;
    const vfs_entry_t* vfs = get_vfs_for_index(stream->vfs_index);
    if (vfs == NULL) {
        errno = EBADF;
        return -1;
    }
    long ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, telldir, stream->drv_dir);
    return ret;
}

void vfs_seekdir(vfs_dir_t* pdir, long loc)
{
    vfs_dir_stream_t *stream = (vfs_dir_stream_t *) pdir;
    const vfs_entry_t* vfs = get_vfs_for_index(stream->vfs_index);
    if (vfs == NULL) {
        errno = EBADF;
        return;
    }
    CHECK_AND_CALL_SUBCOMPONENTV(vfs, dir, seekdir, stream->drv_dir, loc);
}

void vfs_rewinddir(vfs_dir_t* pdir)
{
    vfs_seekdir(pdir, 0);
}

int vfs_closedir(vfs_dir_t* pdir)
{
    vfs_dir_stream_t *stream = (vfs_dir_stream_t *) pdir;
    const vfs_entry_t* vfs = get_vfs_for_index(stream->vfs_index);
    if (vfs == NULL) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, closedir, stream->drv_dir);
    s_dirstream_free(stream);
    return ret;
}

int vfs_mkdir(const char* name, mode_t mode)
{
    const vfs_entry_t* vfs = get_vfs_for_path(name);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs->flags);

    const char* path_within_vfs = translate_path(vfs, name);
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, mkdir, path_within_vfs, mode);
    return ret;
}

int vfs_rmdir(const char* name)
{
    const vfs_entry_t* vfs = get_vfs_for_path(name);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs->flags);

    const char* path_within_vfs = translate_path(vfs, name);
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, rmdir, path_within_vfs);
    return ret;
}

int vfs_access(const char *path, int amode)
{
    int ret;
    const vfs_entry_t* vfs = get_vfs_for_path(path);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }
    const char* path_within_vfs = translate_path(vfs, path);
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, access, path_within_vfs, amode);
    return ret;
}

int vfs_truncate(const char *path, off_t length)
{
    int ret;
    const vfs_entry_t* vfs = get_vfs_for_path(path);
    if (vfs == NULL) {
        errno = ENOENT;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs->flags);

    const char* path_within_vfs = translate_path(vfs, path);
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, truncate, path_within_vfs, length);
    return ret;
}

int vfs_ftruncate(int fd, off_t length)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }

    CHECK_VFS_READONLY_FLAG(vfs->flags);

    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, dir, ftruncate, local_fd, length);
    return ret;
}

#endif // VFS_SUPPORT_DIR

#ifdef VFS_SUPPORT_SELECT

static void call_end_selects(int end_index, const vfs_select_ctx_t *select_ctx)
{
    for (int i = 0; i < end_index; ++i) {
        const vfs_entry_t *vfs = get_vfs_for_index(i);
        const fds_triple_t *item = &select_ctx->triple[i];
        if (vfs != NULL
            && vfs->vfs->select != NULL
            && vfs->vfs->select->end_select != NULL
            && item->isset
        ) {
            vfs_err_t err = vfs->vfs->select->end_select(select_ctx->driver_args[i]);
            if (err != VFS_OK) {
                VFS_LOGD(TAG_VFS, "end_select failed: %s", vfs_err_to_name(err));
            }
        }
    }
}

static inline bool vfs_safe_fd_isset(int fd, const fd_set *fds)
{
    return fds && FD_ISSET(fd, fds);
}

static int set_global_fd_sets(const vfs_select_ctx_t *select_ctx, int size, fd_set *readfds, fd_set *writefds, fd_set *errorfds)
{
    int ret = 0;

    for (int i = 0; i < size; ++i) {
        const fds_triple_t *item = &select_ctx->triple[i];
        if (item->isset) {
            for (int fd = 0; fd < MAX_FDS; ++fd) {
                if (s_fd_table[fd].vfs_index == i) {
                    const int local_fd = s_fd_table[fd].local_fd; // single read -> no locking is required
                    if (readfds && vfs_safe_fd_isset(local_fd, &item->readfds)) {
                        VFS_LOGD(TAG_VFS, "FD %d in readfds was set from VFS ID %d", fd, i);
                        FD_SET(fd, readfds);
                        ++ret;
                    }
                    if (writefds && vfs_safe_fd_isset(local_fd, &item->writefds)) {
                        VFS_LOGD(TAG_VFS, "FD %d in writefds was set from VFS ID %d", fd, i);
                        FD_SET(fd, writefds);
                        ++ret;
                    }
                    if (errorfds && vfs_safe_fd_isset(local_fd, &item->errorfds)) {
                        VFS_LOGD(TAG_VFS, "FD %d in errorfds was set from VFS ID %d", fd, i);
                        FD_SET(fd, errorfds);
                        ++ret;
                    }
                }
            }
        }
    }

    return ret;
}

static void vfs_log_fd_set(const char *fds_name, const fd_set *fds)
{
    if (fds_name && fds) {
        VFS_LOGD(TAG_VFS, "FDs in %s =", fds_name);
        for (int i = 0; i < MAX_FDS; ++i) {
            if (vfs_safe_fd_isset(i, fds)) {
                VFS_LOGD(TAG_VFS, "%d", i);
            }
        }
    }
}

int vfs_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout)
{
    // NOTE: Please see the "Synchronous input/output multiplexing" section of
    // the ESP-IDF Programming Guide (API Reference -> Storage -> Virtual
    // Filesystem) for a general overview of the implementation of VFS select().
    int ret = 0;

    VFS_LOGD(TAG_VFS, "vfs_select starts with nfds = %d", nfds);
    if (timeout) {
        VFS_LOGD(TAG_VFS, "timeout is %lds + %ldus", (long)timeout->tv_sec, timeout->tv_usec);
    }
    vfs_log_fd_set("readfds", readfds);
    vfs_log_fd_set("writefds", writefds);
    vfs_log_fd_set("errorfds", errorfds);

    if (nfds > MAX_FDS || nfds < 0) {
        VFS_LOGD(TAG_VFS, "incorrect nfds");
        errno = EINVAL;
        return -1;
    }

    // Capture s_vfs_upper_bound to a local variable in case a new driver is registered or removed during this actual select()
    // call. s_vfs_upper_bound cannot be protected with a mutex during a select() call (which can be one without a timeout)
    // because that could block the registration of new driver.
    const size_t vfs_count = s_vfs_upper_bound;
    vfs_select_ctx_t *select_ctx = s_select_alloc();
    if (select_ctx == NULL) {
        errno = EAGAIN;
        VFS_LOGD(TAG_VFS, "select context pool is exhausted");
        return -1;
    }
    memset(select_ctx, 0, sizeof(*select_ctx));

    vfs_select_sem_t sel_sem = {
        .is_sem_local = false,
        .sem = NULL,
    };

    int (*socket_select)(int, fd_set *, fd_set *, fd_set *, struct timeval *) = NULL;
    for (int fd = 0; fd < nfds; ++fd) {
        table_lock(s_fd_table_lock);
        const bool is_socket_fd = s_fd_table[fd].permanent;
        const int vfs_index = s_fd_table[fd].vfs_index;
        const int local_fd = s_fd_table[fd].local_fd;
        if (vfs_safe_fd_isset(fd, errorfds)) {
            s_fd_table[fd].has_pending_select = true;
        }
        table_unlock(s_fd_table_lock);

        if (vfs_index < 0) {
            continue;
        }

        if (is_socket_fd) {
            if (!socket_select) {
                // no socket_select found yet so take a look
                if (vfs_safe_fd_isset(fd, readfds) ||
                        vfs_safe_fd_isset(fd, writefds) ||
                        vfs_safe_fd_isset(fd, errorfds)) {
                    const vfs_entry_t *vfs = &s_vfs[vfs_index];
                    socket_select = vfs->vfs->select->socket_select;
                    sel_sem.sem = vfs->vfs->select->get_socket_select_semaphore();
                }
            }
            continue;
        }

        fds_triple_t *item = &select_ctx->triple[vfs_index]; // FD sets for VFS which belongs to fd
        if (vfs_safe_fd_isset(fd, readfds)) {
            item->isset = true;
            FD_SET(local_fd, &item->readfds);
            FD_CLR(fd, readfds);
            VFS_LOGD(TAG_VFS, "removing %d from readfds and adding as local FD %d to fd_set of VFS ID %d", fd, local_fd, vfs_index);
        }
        if (vfs_safe_fd_isset(fd, writefds)) {
            item->isset = true;
            FD_SET(local_fd, &item->writefds);
            FD_CLR(fd, writefds);
            VFS_LOGD(TAG_VFS, "removing %d from writefds and adding as local FD %d to fd_set of VFS ID %d", fd, local_fd, vfs_index);
        }
        if (vfs_safe_fd_isset(fd, errorfds)) {
            item->isset = true;
            FD_SET(local_fd, &item->errorfds);
            FD_CLR(fd, errorfds);
            VFS_LOGD(TAG_VFS, "removing %d from errorfds and adding as local FD %d to fd_set of VFS ID %d", fd, local_fd, vfs_index);
        }
    }

    // all non-socket VFSs have their FD sets in select_ctx->triple
    // the global readfds, writefds and errorfds contain only socket FDs (if
    // there any)

    if (!socket_select) {
        // There is no socket VFS registered or select() wasn't called for
        // any socket. Therefore, we will use our own signalization.
        sel_sem.is_sem_local = true;
        if (g_vfs_os == NULL || g_vfs_os->sem_create == NULL ||
            (sel_sem.sem = g_vfs_os->sem_create()) == NULL) {
            s_select_free(select_ctx);
            errno = ENOMEM;
            VFS_LOGD(TAG_VFS, "cannot create select semaphore");
            return -1;
        }
    }

    for (size_t i = 0; i < vfs_count; ++i) {
        const vfs_entry_t *vfs = get_vfs_for_index(i);
        fds_triple_t *item = &select_ctx->triple[i];

        if (vfs == NULL || vfs->vfs->select == NULL || vfs->vfs->select->start_select == NULL) {
            VFS_LOGD(TAG_VFS, "start_select function callback for this vfs (s_vfs[%d]) is not defined", vfs ? vfs->offset : (int) i);
            continue;
        }

        if (!item->isset) {
            continue;
        }

        // call start_select for all non-socket VFSs with has at least one FD set in readfds, writefds, or errorfds
        // note: it can point to socket VFS but item->isset will be false for that
        VFS_LOGD(TAG_VFS, "calling start_select for VFS ID %d with the following local FDs", i);
        vfs_log_fd_set("readfds", &item->readfds);
        vfs_log_fd_set("writefds", &item->writefds);
        vfs_log_fd_set("errorfds", &item->errorfds);
        vfs_err_t err = vfs->vfs->select->start_select(nfds, &item->readfds, &item->writefds, &item->errorfds, sel_sem,
                select_ctx->driver_args + i);

        if (err != VFS_OK) {
            if (err != VFS_ERR_NOT_SUPPORTED) {
                call_end_selects(i, select_ctx);
            }
            (void) set_global_fd_sets(select_ctx, vfs_count, readfds, writefds, errorfds);
            if (sel_sem.is_sem_local && sel_sem.sem && g_vfs_os && g_vfs_os->sem_destroy) {
                g_vfs_os->sem_destroy(sel_sem.sem);
            }
            sel_sem.sem = NULL;
            s_select_free(select_ctx);
            errno = EINTR;
            VFS_LOGD(TAG_VFS, "start_select failed: %s", vfs_err_to_name(err));
            return -1;
        }
    }

    if (socket_select) {
        VFS_LOGD(TAG_VFS, "calling socket_select with the following FDs");
        vfs_log_fd_set("readfds", readfds);
        vfs_log_fd_set("writefds", writefds);
        vfs_log_fd_set("errorfds", errorfds);
        ret = socket_select(nfds, readfds, writefds, errorfds, timeout);
        VFS_LOGD(TAG_VFS, "socket_select returned %d and the FDs are the following", ret);
        vfs_log_fd_set("readfds", readfds);
        vfs_log_fd_set("writefds", writefds);
        vfs_log_fd_set("errorfds", errorfds);
    } else {
        if (readfds) {
            FD_ZERO(readfds);
        }
        if (writefds) {
            FD_ZERO(writefds);
        }
        if (errorfds) {
            FD_ZERO(errorfds);
        }

        uint32_t timeout_ms = VFS_OS_WAIT_FOREVER;
        if (timeout) {
            uint64_t ms = (uint64_t) timeout->tv_sec * 1000u + ((uint64_t) timeout->tv_usec + 999u) / 1000u;
            /* Round the timeout up (ceil) so that select waits AT LEAST the
             * requested time; the os-hook converts milliseconds to its own
             * tick granularity and rounds up again. */
            if (ms >= (uint64_t) VFS_OS_WAIT_FOREVER) {
                ms = VFS_OS_WAIT_FOREVER - 1;
            }
            timeout_ms = (uint32_t) ms;
            VFS_LOGD(TAG_VFS, "timeout is %ums", timeout_ms);
        }
        VFS_LOGD(TAG_VFS, "waiting without calling socket_select");
        if (g_vfs_os && g_vfs_os->sem_take) {
            g_vfs_os->sem_take(sel_sem.sem, timeout_ms);
        }
    }

    call_end_selects(vfs_count, select_ctx); // for VFSs for start_select was called before

    if (ret >= 0) {
        ret += set_global_fd_sets(select_ctx, vfs_count, readfds, writefds, errorfds);
    }
    if (sel_sem.sem) { // Cleanup the select semaphore
        if (sel_sem.is_sem_local) {
            if (g_vfs_os && g_vfs_os->sem_destroy) {
                g_vfs_os->sem_destroy(sel_sem.sem);
            }
        } else if (socket_select) {
            /* Select might have been triggered from both a socket stack and
             * vfs fds at the same time, and we have to make sure that the
             * socket semaphore is cleared when we exit select(). It is safe,
             * as the semaphore belongs to the calling thread.
             * (Unlike IDF, where get_socket_select_semaphore returns a
             * pointer to the driver's semaphore handle variable, the
             * static-vfs contract is that it returns the semaphore handle
             * itself, so no double dereference here.) */
            if (g_vfs_os && g_vfs_os->sem_take) {
                g_vfs_os->sem_take(sel_sem.sem, 0);
            }
        }
        sel_sem.sem = NULL;
    }
    table_lock(s_fd_table_lock);
    for (int fd = 0; fd < nfds; ++fd) {
        if (s_fd_table[fd].has_pending_close) {
            s_fd_table[fd] = FD_TABLE_ENTRY_UNUSED;
        }
    }
    table_unlock(s_fd_table_lock);
    s_select_free(select_ctx);

    VFS_LOGD(TAG_VFS, "vfs_select returns %d", ret);
    vfs_log_fd_set("readfds", readfds);
    vfs_log_fd_set("writefds", writefds);
    vfs_log_fd_set("errorfds", errorfds);
    return ret;
}

void vfs_select_triggered(vfs_select_sem_t sem)
{
    if (sem.is_sem_local) {
        if (g_vfs_os && g_vfs_os->sem_give) {
            g_vfs_os->sem_give(sem.sem);
        }
    } else {
        // Another way would be to go through s_fd_table and find the VFS
        // which has a permanent FD. But in order to avoid to lock
        // s_fd_table_lock we go through the VFS table.
        for (size_t i = 0; i < s_vfs_upper_bound; ++i) {
            // Note: s_vfs_upper_bound could have changed since the start of vfs_select() call. However, that change doesn't
            // matter here stop_socket_select() will be called for only valid VFS drivers.
            const vfs_entry_t *vfs = get_vfs_for_index(i);
            if (vfs != NULL
                && vfs->vfs->select != NULL
                && vfs->vfs->select->stop_socket_select != NULL
            ) {
                vfs->vfs->select->stop_socket_select(sem.sem);
                break;
            }
        }
    }
}

void vfs_select_triggered_isr(vfs_select_sem_t sem, bool *woken)
{
    if (sem.is_sem_local) {
        if (g_vfs_os && g_vfs_os->sem_give_from_isr) {
            g_vfs_os->sem_give_from_isr(sem.sem, woken);
        }
    } else {
        // Another way would be to go through s_fd_table and find the VFS
        // which has a permanent FD. But in order to avoid to lock
        // s_fd_table_lock we go through the VFS table.
        for (size_t i = 0; i < s_vfs_upper_bound; ++i) {
            // Note: s_vfs_upper_bound could have changed since the start of vfs_select() call. However, that change doesn't
            // matter here stop_socket_select() will be called for only valid VFS drivers.
            const vfs_entry_t *vfs = get_vfs_for_index(i);
            if (vfs != NULL
                && vfs->vfs->select != NULL
                && vfs->vfs->select->stop_socket_select_isr != NULL
            ) {
                vfs->vfs->select->stop_socket_select_isr(sem.sem, woken);
                break;
            }
        }
    }
}

#endif // VFS_SUPPORT_SELECT

#ifdef VFS_SUPPORT_TERMIOS

int vfs_tcgetattr(int fd, struct termios *p)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcgetattr, local_fd, p);
    return ret;
}

int vfs_tcsetattr(int fd, int optional_actions, const struct termios *p)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcsetattr, local_fd, optional_actions, p);
    return ret;
}

int vfs_tcdrain(int fd)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcdrain, local_fd);
    return ret;
}

int vfs_tcflush(int fd, int select)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcflush, local_fd, select);
    return ret;
}

int vfs_tcflow(int fd, int action)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcflow, local_fd, action);
    return ret;
}

pid_t vfs_tcgetsid(int fd)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcgetsid, local_fd);
    return ret;
}

int vfs_tcsendbreak(int fd, int duration)
{
    const vfs_entry_t* vfs = get_vfs_for_fd(fd);
    const int local_fd = get_local_fd(vfs, fd);
    if (vfs == NULL || local_fd < 0) {
        errno = EBADF;
        return -1;
    }
    int ret;
    CHECK_AND_CALL_SUBCOMPONENT(ret, vfs, termios, tcsendbreak, local_fd, duration);
    return ret;
}
#endif // VFS_SUPPORT_TERMIOS

/* Libc syscall aliases (esp-idf style); self-gating, must follow the vfs_*
 * definitions it aliases. */
#include "vfs_calls_alias.inc"
