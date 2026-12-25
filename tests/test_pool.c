/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Unit tests for the static pool allocator (vfs_pool.h).
 */
#include "test_util.h"
#include "test_drv.h"
#include "vfs_os_priv.h"
#include "vfs_pool.h"

#include "vfs/vfs_os_hook.h"

typedef struct {
    int tag;
    long payload;
} pool_obj_t;

VFS_POOL_DECLARE(g_pool, pool_obj_t, 4)

static void test_alloc_free_cycle(void)
{
    pool_obj_t *a = g_pool_alloc();
    pool_obj_t *b = g_pool_alloc();
    pool_obj_t *c = g_pool_alloc();
    pool_obj_t *d = g_pool_alloc();

    CHECK(a != NULL);
    CHECK(b != NULL);
    CHECK(c != NULL);
    CHECK(d != NULL);
    CHECK_NE(a, b);
    CHECK_NE(b, c);
    CHECK_NE(c, d);

    /* exhausted */
    CHECK(g_pool_alloc() == NULL);

    /* free then realloc returns the same slot */
    g_pool_free(b);
    pool_obj_t *b2 = g_pool_alloc();
    CHECK_EQ(b2, b);
    CHECK(g_pool_alloc() == NULL);

    /* free all */
    g_pool_free(a);
    g_pool_free(b2);
    g_pool_free(c);
    g_pool_free(d);
    pool_obj_t *p = g_pool_alloc();
    CHECK(p != NULL);
    g_pool_free(p);
}

static void test_free_ignores_stray_pointer(void)
{
    pool_obj_t external;
    g_pool_free(&external); /* must be ignored, not corrupt the bitmap */

    pool_obj_t *slots[4];
    for (int i = 0; i < 4; i++) {
        slots[i] = g_pool_alloc();
        CHECK(slots[i] != NULL);
    }
    CHECK(g_pool_alloc() == NULL);
    for (int i = 0; i < 4; i++) {
        g_pool_free(slots[i]);
    }
    /* pool still fully available afterwards */
    for (int i = 0; i < 4; i++) {
        slots[i] = g_pool_alloc();
        CHECK(slots[i] != NULL);
    }
    for (int i = 0; i < 4; i++) {
        g_pool_free(slots[i]);
    }
}

static void test_slot_contents_are_writable(void)
{
    pool_obj_t *p = g_pool_alloc();
    CHECK(p != NULL);
    p->tag = 42;
    p->payload = 424242;
    CHECK_EQ(p->tag, 42);
    CHECK_EQ(p->payload, 424242);
    g_pool_free(p);
}

int main(void)
{
    test_alloc_free_cycle();
    test_free_ignores_stray_pointer();
    test_slot_contents_are_writable();
    TEST_DONE();
}
