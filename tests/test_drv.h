/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * In-memory test driver standing in for real backends (uart, FS, socket).
 * All operations record call counters and forward-declared behavior knobs
 * into a per-instance context, so tests can assert dispatch behavior.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "vfs/vfs.h"

#define TESTFS_MAX_LOCAL_FDS 128
#define TESTFS_MAX_DIR_ENTRIES 4

typedef struct {
    /* knobs */
    bool open_fail;             /* open() returns -1 with ENOENT */
    int max_fds;                /* clamp on simultaneous local fds, 0 = TESTFS_MAX_LOCAL_FDS */
    bool fail_start_select;     /* start_select returns an error */
    vfs_err_t start_select_err;
    bool fail_end_select;
    bool select_ready;          /* end_select re-adds watched fds to fd_sets */
    bool has_dir_ops;           /* include dir subcomponent in ops */

    /* counters */
    int open_calls, close_calls, read_calls, write_calls, lseek_calls;
    int fstat_calls, fcntl_calls, ioctl_calls, fsync_calls, pread_calls, pwrite_calls;
    int stat_calls, opendir_calls, readdir_calls, closedir_calls, mkdir_calls, rmdir_calls;
    int unlink_calls, rename_calls, access_calls, truncate_calls, utime_calls;
    int telldir_calls, seekdir_calls, readdir_r_calls;
    int start_select_calls, end_select_calls, socket_select_calls;
    int stop_socket_select_calls, get_socket_sem_calls;

    /* state */
    bool fd_in_use[TESTFS_MAX_LOCAL_FDS];
    char last_path[64];
    vfs_select_sem_t last_select_sem;
    void *socket_sem;           /* lazily created for socket-select tests */
    fd_set *sel_read, *sel_write, *sel_error;
    int sel_fd_count;
    int dir_pos;
    struct dirent dirent;       /* filled by readdir */
    char last_arg_path[64];
} testfs_ctx_t;

/** Fill a context with default knob values. */
void testfs_init_ctx(testfs_ctx_t *ctx);

/**
 * Get the ops table to register this driver.
 *
 * use_context=true  -> ops filled with the _p (context) variants
 * use_context=false -> plain variants; testfs_set_default_ctx() must be used
 */
const vfs_fs_ops_t *testfs_get_ops(bool use_context);

/** Select subcomponent ops (registered by the test via a copy or by
 *  testfs_make_ops_with_select). */
const vfs_select_ops_t *testfs_get_select_ops(void);

/** Build a vfs_ops_t (flat form) with fs + (optional) select ops of this driver. */
void testfs_make_flat_ops(vfs_ops_t *out, testfs_ctx_t *ctx, bool use_context, bool with_select);

/** Context used by the plain (non-context) variant of the ops. */
void testfs_set_default_ctx(testfs_ctx_t *ctx);

/** Trigger readiness for a select started with this driver's sem. */
void testfs_trigger_select(testfs_ctx_t *ctx);

/** Unregister every registered VFS (test teardown). */
void test_teardown_unregister_all(void);
